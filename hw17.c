/*
 * 과제 17: 보간 탐색과 색인 검색의 성능 분석
 *
 * - CSV 학생 데이터를 읽어 총점(국어+영어+수학)을 계산하고 총점 오름차순으로 정렬한다.
 * - [Experiment 1] 이진 탐색 vs 보간 탐색 (동일 총점 학생 전부 검색)
 * - [Experiment 2] 색인표 크기 m 에 따른 색인 순차 검색 성능
 *
 * 빌드: cl /O2 /utf-8 hw17.c          (gcc: gcc -O2 -std=c99 -o hw17 hw17.c)
 * 실행: hw17                                  (기본 CSV, 예시 총점 150 검색 + 실험)
 *       hw17 dataset_id_ascending_1.csv 150 7 (지정 총점들을 검색해 학생 전부 출력 + 실험)
 */
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
#endif
#if defined(__MINGW32__) && !defined(__USE_MINGW_ANSI_STDIO)
#define __USE_MINGW_ANSI_STDIO 1
#endif
#ifndef _WIN32
#define _POSIX_C_SOURCE 199309L   /* gcc -std=c99 에서도 clock_gettime 을 쓰기 위함 */
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>              /* 고해상도 타이머 QueryPerformanceCounter */
#endif

#define DEFAULT_CSV   "dataset_id_ascending_1.csv"
#define DEFAULT_CSV2  "dataset_id_ascending (1).csv"   /* 내려받을 때 이름이 바뀐 경우 */
#define KEY_MIN       0       /* 과목 점수 0~100 기준으로 가능한 총점 전체를 검색 키로 사용 */
#define KEY_MAX       300
#define NUM_KEYS      (KEY_MAX - KEY_MIN + 1)
#ifndef TRIALS
#define TRIALS        5       /* 실행시간 측정 반복(시행) 횟수 */
#endif
#ifndef MIN_TRIAL_SEC
#define MIN_TRIAL_SEC 0.10    /* 한 시행은 최소 이 시간 이상 키 세트 전체를 반복 */
#endif
#ifndef MIN_BUILD_SEC
#define MIN_BUILD_SEC 0.02    /* 색인표 생성 시간: 최소 이 시간 이상 생성을 반복한 뒤 1회 평균 */
#endif

typedef struct {
    int  id;
    char name[32];
    char gender;
    int  kor, eng, math;
    int  total;
} Student;

typedef struct {
    int max_total;   /* 구간의 최대 총점 (= 구간 마지막 원소의 총점) */
    int start;       /* 구간 시작 위치 */
} IndexEntry;

/* 검색 결과: 총점이 key 인 학생은 s[first] ~ s[first+count-1] (count==0 이면 검색 실패) */
typedef struct {
    int first;
    int count;
} Result;

/* ------------------------------------------------------------------ */
/* 숫자 비교 카운터: 원소의 총점과 검색 키(또는 색인표의 최대 총점과 키)를
 * 비교할 때마다 cmp_total()을 한 번 호출하고, 그 호출 1회를 비교 1회로 센다.
 * 인덱스(lo, hi) 같은 위치 비교는 세지 않는다.                          */
static long long g_cmp = 0;

static int cmp_total(int value, int key)
{
    g_cmp++;
    return (value > key) - (value < key);   /* value<key:-1, ==:0, >:1 */
}

/* ------------------------------------------------------------------ */
/* CSV 읽기                                                             */
static Student *load_csv(const char *path, int *out_n)
{
    FILE *fp = fopen(path, "r");
    char line[256];
    Student *arr = NULL;
    int n = 0, cap = 0;

    if (fp == NULL) {
        fprintf(stderr, "Cannot open file: %s\n", path);
        return NULL;
    }
    if (fgets(line, sizeof line, fp) == NULL) {      /* 헤더 */
        fclose(fp);
        fprintf(stderr, "Empty file: %s\n", path);
        return NULL;
    }
    while (fgets(line, sizeof line, fp) != NULL) {
        Student st;
        if (sscanf(line, "%d,%31[^,],%c,%d,%d,%d",
                   &st.id, st.name, &st.gender, &st.kor, &st.eng, &st.math) != 6)
            continue;
        st.total = st.kor + st.eng + st.math;
        if (n == cap) {
            Student *tmp;
            cap = cap ? cap * 2 : 1024;
            tmp = (Student *)realloc(arr, (size_t)cap * sizeof *arr);
            if (tmp == NULL) {
                free(arr);
                fclose(fp);
                fprintf(stderr, "Out of memory\n");
                return NULL;
            }
            arr = tmp;
        }
        arr[n++] = st;
    }
    fclose(fp);
    *out_n = n;
    return arr;
}

/* 정렬 기준: 총점 오름차순, 총점이 같으면 학번 오름차순 (결과가 항상 같도록) */
static int by_total_then_id(const void *a, const void *b)
{
    const Student *x = (const Student *)a, *y = (const Student *)b;
    if (x->total != y->total) return (x->total > y->total) - (x->total < y->total);
    return (x->id > y->id) - (x->id < y->id);
}

/* ------------------------------------------------------------------ */
/* 동일 총점 확장 (이진 탐색, 보간 탐색 공통)
 * 탐색으로 찾은 위치 p 에서 왼쪽·오른쪽으로 같은 총점이 이어지는지 하나씩 비교한다.
 * 다른 총점(또는 배열 끝)을 만나면 멈춘다. 멈추게 한 비교도 센다.           */
static Result expand_equal(const Student *s, int n, int p, int key)
{
    Result r;
    int lo = p, hi = p;
    while (lo - 1 >= 0 && cmp_total(s[lo - 1].total, key) == 0) lo--;
    while (hi + 1 < n  && cmp_total(s[hi + 1].total, key) == 0) hi++;
    r.first = lo;
    r.count = hi - lo + 1;
    return r;
}

/* 이진 탐색: 키와 일치하는 위치 하나를 반환, 없으면 -1
 * 반복 1회 = 가운데 원소와 3방향 비교 1회                                  */
static int binary_search(const Student *s, int n, int key, long long *probes)
{
    int lo = 0, hi = n - 1;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        int c;
        (*probes)++;
        c = cmp_total(s[mid].total, key);
        if (c == 0) return mid;
        if (c < 0) lo = mid + 1;
        else       hi = mid - 1;
    }
    return -1;
}

/* 보간 탐색: 키와 일치하는 위치 하나를 반환, 없으면 -1
 *   pos = lo + (key - a[lo]) * (hi - lo) / (a[hi] - a[lo])
 * 위치를 계산하려면 a[lo] < key < a[hi] 를 먼저 확인해야 한다(범위 확인).
 *  - key 가 범위 밖이면 그 자리에서 검색 실패
 *  - a[lo] 또는 a[hi] 가 key 와 같으면 그 위치가 답
 *  - 확인 후에는 a[lo] < key < a[hi] 이므로 분모가 0이 될 수 없다.
 * 경계가 바뀌지 않은 쪽은 이전 확인 결과가 그대로 유효하므로 다시 비교하지 않는다.
 * probes 는 계산한 위치(pos)를 비교한 횟수(= 반복 횟수)다.                      */
static int interpolation_search(const Student *s, int n, int key, long long *probes)
{
    int lo = 0, hi = n - 1;
    int check_lo = 1, check_hi = 1;
    while (lo <= hi) {
        int c, pos;
        if (check_lo) {
            c = cmp_total(s[lo].total, key);
            if (c > 0)  return -1;           /* key < a[lo] */
            if (c == 0) return lo;
        }
        if (check_hi) {
            c = cmp_total(s[hi].total, key);
            if (c < 0)  return -1;           /* key > a[hi] */
            if (c == 0) return hi;
        }
        /* 여기서 a[lo] < key < a[hi] 이므로 lo < hi, lo <= pos < hi */
        pos = lo + (int)((long long)(key - s[lo].total) * (hi - lo)
                         / (s[hi].total - s[lo].total));
        (*probes)++;
        c = cmp_total(s[pos].total, key);
        if (c == 0) return pos;
        if (c < 0) { lo = pos + 1; check_lo = 1; check_hi = 0; }
        else       { hi = pos - 1; check_hi = 1; check_lo = 0; }
    }
    return -1;
}

/* 탐색 + 동일 총점 확장. 탐색 단계 / 확장 단계 비교 횟수를 따로 누적한다. */
typedef int (*SearchFn)(const Student *, int, int, long long *);

static Result search_all(SearchFn fn, const Student *s, int n, int key,
                         long long *cmp_search, long long *cmp_expand, long long *probes)
{
    Result r = { -1, 0 };
    long long c0 = g_cmp;
    int p = fn(s, n, key, probes);
    long long c1 = g_cmp;
    *cmp_search += c1 - c0;
    if (p >= 0) {
        r = expand_equal(s, n, p, key);
        *cmp_expand += g_cmp - c1;
    }
    return r;
}

/* ------------------------------------------------------------------ */
/* 색인표: 데이터를 m개의 연속 구간으로 나누고(크기 차이 최대 1)
 * 각 구간의 최대 총점과 시작 위치를 저장한다.                               */
static void build_index(const Student *s, int n, int m, IndexEntry *idx)
{
    int i;
    for (i = 0; i < m; i++) {
        int start = (int)((long long)i * n / m);
        int end   = (int)((long long)(i + 1) * n / m) - 1;
        idx[i].start     = start;
        idx[i].max_total = s[end].total;
    }
}

/* 색인 검색
 * 1) 색인표를 처음부터 순차로 보며 key <= max_total 인 첫 구간을 찾는다.
 *    (앞 구간의 최대 총점은 key 보다 작으므로 key 의 첫 위치는 반드시 이 구간에 있다)
 * 2) 그 구간 시작부터 순차 탐색한다. 총점이 key 보다 커지면 멈춘다.
 *    동일 총점이 구간 경계를 넘어 이어질 수 있으므로 구간 끝에서 멈추지 않고
 *    key 와 다른 총점이 나올 때까지 계속 본다.                                    */
/* 1단계: 색인표 탐색. key <= max_total 인 첫 구간 번호 (없으면 m) */
static int index_lookup(const IndexEntry *idx, int m, int key)
{
    int i;
    for (i = 0; i < m; i++)
        if (cmp_total(idx[i].max_total, key) >= 0) break;
    return i;
}

/* 2단계: 구간 내부 순차 탐색 (seg 구간 시작부터, 동일 총점은 구간 경계를 넘어서도 계속) */
static Result segment_scan(const Student *s, int n, const IndexEntry *idx, int m,
                           int seg, int key)
{
    Result r = { -1, 0 };
    int j;
    if (seg == m) return r;                  /* key 가 전체 최댓값보다 큼 */
    for (j = idx[seg].start; j < n; j++) {
        int c = cmp_total(s[j].total, key);
        if (c < 0) continue;
        if (c > 0) break;
        if (r.count == 0) r.first = j;
        r.count++;
    }
    return r;
}

static Result indexed_search(const Student *s, int n, const IndexEntry *idx, int m,
                             int key, long long *cmp_index, long long *cmp_inner)
{
    long long c0 = g_cmp, c1;
    int seg = index_lookup(idx, m, key);
    Result r;
    c1 = g_cmp;
    *cmp_index += c1 - c0;
    r = segment_scan(s, n, idx, m, seg, key);
    *cmp_inner += g_cmp - c1;
    return r;
}

/* ------------------------------------------------------------------ */
/* 고해상도 시계(초). clock()은 Windows에서 해상도가 약 1ms라 짧은 구간을 잴 수 없다. */
static double now_sec(void)
{
#ifdef _WIN32
    static LARGE_INTEGER freq;
    LARGE_INTEGER t;
    if (freq.QuadPart == 0) QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart / (double)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec + ts.tv_nsec / 1e9;
#endif
}

/* 결과 일치를 확인하고 최적화로 탐색이 사라지지 않게 하는 값 */
static volatile long long g_sink = 0;

typedef struct {
    double avg_cmp, avg_cmp_ok, avg_cmp_fail;   /* 키 1개당 평균 비교 (전체/성공/실패) */
    double avg_search, avg_expand, avg_probes;  /* 탐색 단계 / 확장 단계 / 위치 비교 횟수 */
    double avg_time_ns;                         /* 키 1개당 평균 실행시간 */
    long long rounds;                           /* 시간 측정에 쓴 키 세트 반복 횟수(전 시행 합) */
} Stat;

/* Experiment 1: 탐색 함수 하나에 대해 비교 횟수와 실행시간을 측정 */
static Stat measure_exp1(SearchFn fn, const Student *s, int n, const int *keys, int nk,
                         int n_ok, Result *res_out)
{
    Stat st;
    long long cs = 0, ce = 0, pr = 0, sum_ok = 0, sum_fail = 0;
    double total_time = 0.0;
    long long total_rounds = 0;
    int k, t;

    /* 비교 횟수: 결정적이므로 키 세트 1회로 정확히 구한다 */
    for (k = 0; k < nk; k++) {
        long long b = cs + ce;
        res_out[k] = search_all(fn, s, n, keys[k], &cs, &ce, &pr);
        if (res_out[k].count > 0) sum_ok += cs + ce - b;
        else                      sum_fail += cs + ce - b;
    }
    st.avg_search   = (double)cs / nk;
    st.avg_expand   = (double)ce / nk;
    st.avg_probes   = (double)pr / nk;
    st.avg_cmp      = (double)(cs + ce) / nk;
    st.avg_cmp_ok   = n_ok      ? (double)sum_ok / n_ok : 0.0;
    st.avg_cmp_fail = nk - n_ok ? (double)sum_fail / (nk - n_ok) : 0.0;

    /* 실행시간: TRIALS번 시행, 각 시행은 MIN_TRIAL_SEC 이상 키 세트 전체를 반복 */
    for (t = 0; t < TRIALS; t++) {
        long long rounds = 0, d1 = 0, d2 = 0, d3 = 0;
        double t0 = now_sec(), el;
        do {
            for (k = 0; k < nk; k++) {
                Result r = search_all(fn, s, n, keys[k], &d1, &d2, &d3);
                g_sink += r.count;
            }
            rounds++;
            el = now_sec() - t0;
        } while (el < MIN_TRIAL_SEC);
        total_time   += el;
        total_rounds += rounds;
    }
    st.rounds      = total_rounds;
    st.avg_time_ns = total_time * 1e9 / ((double)total_rounds * nk);
    return st;
}

typedef struct {
    int m;
    double avg_cmp, avg_index, avg_inner;
    double avg_time_ns;                  /* 색인 검색 전체 (키 1개당) */
    double index_time_ns, inner_time_ns; /* 색인표 탐색만 / 구간 내부 탐색만 (키 1개당) */
    double build_ns;
    long long rounds;
} IdxStat;

/* 키 세트 전체에 대해 BODY 를 TRIALS번(각 MIN_TRIAL_SEC 이상) 반복하고 키 1개당 평균 ns */
#define TIME_PHASE(out_ns, BODY)                                         \
    do {                                                                 \
        double tt_ = 0.0; long long rr_ = 0; int t_, k_;                 \
        for (t_ = 0; t_ < TRIALS; t_++) {                                \
            double s0_ = now_sec(), el_;                                 \
            do {                                                         \
                for (k_ = 0; k_ < nk; k_++) { BODY; }                    \
                rr_++;                                                   \
                el_ = now_sec() - s0_;                                   \
            } while (el_ < MIN_TRIAL_SEC);                               \
            tt_ += el_;                                                  \
        }                                                                \
        (out_ns) = tt_ * 1e9 / ((double)rr_ * nk);                       \
    } while (0)

static IdxStat measure_exp2(const Student *s, int n, int m, const int *keys, int nk,
                            const Result *ref, int *mismatch)
{
    IdxStat st;
    IndexEntry *idx = (IndexEntry *)malloc((size_t)m * sizeof *idx);
    int *seg = (int *)malloc((size_t)nk * sizeof *seg);
    long long ci = 0, cn = 0, total_rounds = 0, builds = 0;
    double total_time = 0.0, t0, el;
    int k, t;

    st.m = m;
    if (idx == NULL || seg == NULL) {
        fprintf(stderr, "Out of memory\n");
        exit(1);
    }

    /* 색인표 생성 비용 (검색 비용과 별도): MIN_BUILD_SEC 이상 반복해서 1회 평균 */
    t0 = now_sec();
    do {
        build_index(s, n, m, idx);
        g_sink += idx[m - 1].max_total;
        builds++;
        el = now_sec() - t0;
    } while (el < MIN_BUILD_SEC);
    st.build_ns = el * 1e9 / (double)builds;

    /* 비교 횟수 + 결과 검증 */
    for (k = 0; k < nk; k++) {
        Result r = indexed_search(s, n, idx, m, keys[k], &ci, &cn);
        if (r.count != ref[k].count || (r.count > 0 && r.first != ref[k].first))
            (*mismatch)++;
    }
    st.avg_index = (double)ci / nk;
    st.avg_inner = (double)cn / nk;
    st.avg_cmp   = (double)(ci + cn) / nk;

    /* 실행시간 (색인 검색 전체) */
    for (t = 0; t < TRIALS; t++) {
        long long rounds = 0, d1 = 0, d2 = 0;
        t0 = now_sec();
        do {
            for (k = 0; k < nk; k++) {
                Result r = indexed_search(s, n, idx, m, keys[k], &d1, &d2);
                g_sink += r.count;
            }
            rounds++;
            el = now_sec() - t0;
        } while (el < MIN_TRIAL_SEC);
        total_time   += el;
        total_rounds += rounds;
    }
    st.rounds      = total_rounds;
    st.avg_time_ns = total_time * 1e9 / ((double)total_rounds * nk);

    /* 단계별 실행시간: 색인표 탐색만, 구간 내부 탐색만 따로 잰다.
     * 구간 내부 탐색은 미리 구해 둔 구간 번호(seg)에서 시작한다. */
    for (k = 0; k < nk; k++) seg[k] = index_lookup(idx, m, keys[k]);
    TIME_PHASE(st.index_time_ns, g_sink += index_lookup(idx, m, keys[k_]));
    TIME_PHASE(st.inner_time_ns,
               g_sink += segment_scan(s, n, idx, m, seg[k_], keys[k_]).count);

    free(seg);
    free(idx);
    return st;
}

/* ------------------------------------------------------------------ */
static void print_students(const Student *s, int n, int key)
{
    long long d1 = 0, d2 = 0, d3 = 0;
    Result r = search_all(binary_search, s, n, key, &d1, &d2, &d3);
    int i;
    printf("Search total = %d : ", key);
    if (r.count == 0) {
        printf("No student found\n\n");
        return;
    }
    printf("%d student(s)\n", r.count);
    for (i = 0; i < r.count; i++) {
        const Student *p = &s[r.first + i];
        printf("  [%d/%d] ID %d  %-12s %c  KOR %3d  ENG %3d  MATH %3d  TOTAL %3d\n",
               i + 1, r.count, p->id, p->name, p->gender, p->kor, p->eng, p->math, p->total);
    }
    printf("\n");
}

#ifdef ANALYSIS
/* README 분석용 추가 통계 (gcc -O2 -DANALYSIS 로 빌드했을 때만 출력) */
static unsigned long xs_state = 20261109UL;
static unsigned long xorshift32(void)
{
    unsigned long x = xs_state;
    x ^= (x << 13) & 0xFFFFFFFFUL;
    x ^= x >> 17;
    x ^= (x << 5) & 0xFFFFFFFFUL;
    xs_state = x & 0xFFFFFFFFUL;
    return xs_state;
}

static int cmp_int_total(const void *a, const void *b)
{
    int x = ((const Student *)a)->total, y = ((const Student *)b)->total;
    return (x > y) - (x < y);
}

/* 첫 보간 위치가 key 구간 [first, last] 에서 몇 칸 떨어졌는지 */
static int first_probe_gap(const Student *s, int n, int key, Result r)
{
    int pos;
    if (r.count == 0 || key <= s[0].total || key >= s[n - 1].total) return 0;
    pos = (int)((long long)(key - s[0].total) * (n - 1) / (s[n - 1].total - s[0].total));
    if (pos < r.first) return r.first - pos;
    if (pos > r.first + r.count - 1) return pos - (r.first + r.count - 1);
    return 0;
}

static void compare_on(const char *label, const Student *s, int n, const int *keys, int nk)
{
    long long bp = 0, bs = 0, be = 0, ip = 0, is = 0, ie = 0, gap = 0;
    int k, ok = 0;
    for (k = 0; k < nk; k++) {
        Result r = search_all(binary_search, s, n, keys[k], &bs, &be, &bp);
        search_all(interpolation_search, s, n, keys[k], &is, &ie, &ip);
        if (r.count > 0) { ok++; gap += first_probe_gap(s, n, keys[k], r); }
    }
    printf("  %-26s probes B %5.2f / I %5.2f   search cmp B %5.2f / I %5.2f   "
           "1st-probe gap %7.1f\n", label,
           (double)bp / nk, (double)ip / nk, (double)bs / nk, (double)is / nk,
           ok ? (double)gap / ok : 0.0);
}

static void analysis(const Student *s, int n, const int *keys, int nk)
{
    int b, k, i;
    printf("\n===== ANALYSIS =====\n");

    /* 1) 총점 분포와 구간별 탐색 비용 */
    printf("[A1] Total distribution and per-range search cost (keys in each range)\n");
    printf("  Range     Students  Keys  Probes(B)  Probes(I)  Search(B)  Search(I)  Gap(I)\n");
    for (b = 0; b <= 300; b += 25) {
        long long bp = 0, bs = 0, be = 0, ip = 0, is = 0, ie = 0, gap = 0;
        int nk_b = 0, cnt = 0, ok = 0;
        for (i = 0; i < n; i++) if (s[i].total >= b && s[i].total < b + 25) cnt++;
        for (k = 0; k < nk; k++) {
            Result r;
            if (keys[k] < b || keys[k] >= b + 25) continue;
            nk_b++;
            r = search_all(binary_search, s, n, keys[k], &bs, &be, &bp);
            search_all(interpolation_search, s, n, keys[k], &is, &ie, &ip);
            if (r.count > 0) { ok++; gap += first_probe_gap(s, n, keys[k], r); }
        }
        if (nk_b == 0) continue;
        printf("  %3d-%3d  %8d  %4d  %9.2f  %9.2f  %9.2f  %9.2f  %6.0f\n",
               b, b + 24, cnt, nk_b,
               (double)bp / nk_b, (double)ip / nk_b, (double)bs / nk_b, (double)is / nk_b,
               ok ? (double)gap / ok : 0.0);
    }

    /* 2) 학생 수 가중 평균: 학생 한 명을 골라 그 총점을 검색하는 경우 */
    {
        long long bp = 0, bs = 0, be = 0, ip = 0, is = 0, ie = 0;
        for (i = 0; i < n; i++) {
            search_all(binary_search, s, n, s[i].total, &bs, &be, &bp);
            search_all(interpolation_search, s, n, s[i].total, &is, &ie, &ip);
        }
        printf("\n[A2] Weighted by students (search the total of every student once)\n");
        printf("  Binary        probes %5.2f  search %5.2f  expand %6.2f  total %6.2f\n",
               (double)bp / n, (double)bs / n, (double)be / n, (double)(bs + be) / n);
        printf("  Interpolation probes %5.2f  search %5.2f  expand %6.2f  total %6.2f\n",
               (double)ip / n, (double)is / n, (double)ie / n, (double)(is + ie) / n);
    }

    /* 3) 같은 크기의 균등분포 데이터와 비교 (분포의 영향만 분리) */
    {
        Student *u = (Student *)calloc((size_t)n, sizeof *u);
        if (u == NULL) return;
        for (i = 0; i < n; i++) u[i].total = (int)(xorshift32() % 301UL);
        qsort(u, (size_t)n, sizeof *u, cmp_int_total);
        printf("\n[A3] Real data vs uniform data (same n, totals uniform in 0~300, seed 20261109)\n");
        compare_on("Real (bell-shaped)", s, n, keys, nk);
        compare_on("Uniform", u, n, keys, nk);
        free(u);
    }
}
#endif

int main(int argc, char *argv[])
{
    static const int m_list[] = { 1, 2, 5, 10, 20, 30, 50, 75, 100, 125, 150,
                                  160, 170, 180, 190, 200, 225, 250, 300, 400,
                                  500, 750, 1000, 2000, 5000 };
    const int n_m = (int)(sizeof m_list / sizeof m_list[0]);
    const char *path = argc > 1 ? argv[1] : DEFAULT_CSV;
    Student *s;
    int n = 0, i, k, n_ok = 0, distinct = 0, max_dup = 0, run = 0, mismatch = 0;
    int keys[NUM_KEYS];
    Result res_bin[NUM_KEYS], res_int[NUM_KEYS];
    Stat sb, si;
    IdxStat best_c, best_t;

    if (argc <= 1) {                          /* 기본 파일이 없으면 두 번째 이름으로 시도 */
        FILE *fp = fopen(path, "r");
        if (fp != NULL) fclose(fp);
        else path = DEFAULT_CSV2;
    }
    s = load_csv(path, &n);
    if (s == NULL) return 1;
    if (n == 0) {
        fprintf(stderr, "No student data\n");
        free(s);
        return 1;
    }
    qsort(s, (size_t)n, sizeof *s, by_total_then_id);

    /* 데이터 요약 */
    for (i = 0; i < n; i++) {
        run = (i > 0 && s[i].total == s[i - 1].total) ? run + 1 : 1;
        if (run == 1) distinct++;
        if (run > max_dup) max_dup = run;
    }
    printf("Students : %d   Total range : %d ~ %d   Distinct totals : %d   "
           "Max same-total : %d\n\n", n, s[0].total, s[n - 1].total, distinct, max_dup);

    /* 검색 예시: 인자로 받은 총점, 없으면 150 */
    if (argc > 2) {
        for (i = 2; i < argc; i++) print_students(s, n, atoi(argv[i]));
    } else {
        print_students(s, n, 150);
    }

    /* 검색 키: KEY_MIN ~ KEY_MAX 의 모든 정수 (데이터에 있는 총점 = 성공, 없는 총점 = 실패) */
    for (k = 0; k < NUM_KEYS; k++) keys[k] = KEY_MIN + k;

    /* ---------------- Experiment 1 ---------------- */
    for (k = 0; k < NUM_KEYS; k++) {          /* 성공 키 개수 (측정과 무관한 사전 계산) */
        long long d1 = 0, d2 = 0, d3 = 0;
        if (search_all(binary_search, s, n, keys[k], &d1, &d2, &d3).count > 0) n_ok++;
    }
    sb = measure_exp1(binary_search,        s, n, keys, NUM_KEYS, n_ok, res_bin);
    si = measure_exp1(interpolation_search, s, n, keys, NUM_KEYS, n_ok, res_int);
    for (k = 0; k < NUM_KEYS; k++)
        if (res_bin[k].count != res_int[k].count ||
            (res_bin[k].count > 0 && res_bin[k].first != res_int[k].first))
            mismatch++;

    printf("Search keys : total %d ~ %d (%d keys, success %d / fail %d), "
           "time = %d trials x >= %.2f s each\n\n",
           KEY_MIN, KEY_MAX, NUM_KEYS, n_ok, NUM_KEYS - n_ok, TRIALS, MIN_TRIAL_SEC);

    printf("[Experiment 1]\n");
    printf("Method                 Avg.Comparisons    Avg.Time\n");
    printf("------------------------------------------------------\n");
    printf("Binary Search          %15.2f    %8.1f ns\n", sb.avg_cmp, sb.avg_time_ns);
    printf("Interpolation Search   %15.2f    %8.1f ns\n", si.avg_cmp, si.avg_time_ns);
    printf("\n");
    printf("  Breakdown (per key)    Search  Expand  Probes  Success  Fail   Rounds\n");
    printf("  Binary Search        %7.2f %7.2f %7.2f %8.2f %5.2f %8lld\n",
           sb.avg_search, sb.avg_expand, sb.avg_probes, sb.avg_cmp_ok, sb.avg_cmp_fail, sb.rounds);
    printf("  Interpolation Search %7.2f %7.2f %7.2f %8.2f %5.2f %8lld\n",
           si.avg_search, si.avg_expand, si.avg_probes, si.avg_cmp_ok, si.avg_cmp_fail, si.rounds);
    printf("  (Search = locating one match, Expand = collecting all same-total students,\n"
           "   Probes = middle/interpolated position checks)\n\n");

    /* ---------------- Experiment 2 ---------------- */
    printf("[Experiment 2]\n");
    printf("Index Size (m)    Avg.Comparisons    Avg.Time\n");
    printf("------------------------------------------------------\n");
    best_c.avg_cmp = 1e300;
    best_t.avg_time_ns = 1e300;
    best_c.m = best_t.m = 0;
    {
        IdxStat all[sizeof m_list / sizeof m_list[0]];
        for (i = 0; i < n_m; i++) {
            if (m_list[i] > n) { all[i].m = 0; continue; }
            all[i] = measure_exp2(s, n, m_list[i], keys, NUM_KEYS, res_bin, &mismatch);
            printf("%-14d %18.2f    %8.1f ns\n", all[i].m, all[i].avg_cmp, all[i].avg_time_ns);
            if (all[i].avg_cmp < best_c.avg_cmp) best_c = all[i];
            if (all[i].avg_time_ns < best_t.avg_time_ns) best_t = all[i];
        }
        printf("\nBest Index Size : %d\n", best_c.m);
        printf("  (by average comparisons; fastest average time was m = %d)\n\n", best_t.m);

        printf("  Breakdown (per key)  Cmp:Index  Cmp:Inner  Time:Index  Time:Inner       Build   Rounds\n");
        for (i = 0; i < n_m; i++) {
            if (all[i].m == 0) continue;
            printf("  m = %-5d          %10.2f %10.2f %8.1f ns %8.1f ns %9.1f ns %7lld\n",
                   all[i].m, all[i].avg_index, all[i].avg_inner,
                   all[i].index_time_ns, all[i].inner_time_ns, all[i].build_ns, all[i].rounds);
        }
        printf("  (Index = index table search, Inner = sequential search in segment,\n"
               "   Build = index table construction time per build, measured separately from search)\n\n");
    }

    printf("Result check : %s (binary / interpolation / indexed for all m)\n",
           mismatch == 0 ? "all methods returned the same students" : "MISMATCH FOUND");

#ifdef ANALYSIS
    analysis(s, n, keys, NUM_KEYS);
#endif

    free(s);
    return mismatch == 0 ? 0 : 2;
}
