/*
 * 과제 18: 해시 함수와 해시 테이블의 성능 비교
 * 빌드: cl /O2 /utf-8 hw18.c          (gcc: gcc -O2 -std=c99 -o hw18 hw18.c)
 * 실행: hw18                          (기본 CSV: "dataset_id_ascending(100 sampled).csv")
 *       hw18 data.csv 100141 100000   (CSV 지정 + 원하는 학번 검색 결과 출력)
 *
 * 분석용 통계(전체 학생 데이터에서 100명을 여러 번 뽑아 충돌 횟수 평균 비교)까지 보려면:
 *   cl /O2 /utf-8 /DANALYSIS /Fe:hw18_analysis.exe hw18.c
 *   (같은 폴더에 전체 데이터 "dataset_id_ascending (1).csv"가 있어야 함)
 *
 * 해시 테이블
 *  - m개의 버킷, 버킷마다 s개의 슬롯 -> 슬롯 m*s개를 일렬로 놓은 배열
 *  - 버킷 b의 슬롯은 b*s ~ b*s+s-1
 *  - 해시 함수가 시작 버킷을 정하고, 그 버킷의 첫 슬롯부터 한 칸씩 확인한다(선형 조사).
 *    테이블 끝(슬롯 m*s-1)을 지나면 슬롯 0으로 돌아간다. 검색도 같은 순서를 쓴다.
 *  - 충돌 1회 : 삽입 중 다른 키가 들어 있는 슬롯을 만난 횟수 1
 *  - 탐사 길이: 한 번의 삽입에서 확인한 슬롯 수 (빈 슬롯을 찾은 마지막 확인 포함)
 */
#if defined(_WIN32) && !defined(_CRT_SECURE_NO_WARNINGS)
#define _CRT_SECURE_NO_WARNINGS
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

#ifdef _MSC_VER
#define NOINLINE __declspec(noinline)
#else
#define NOINLINE __attribute__((noinline))
#endif

#define DEFAULT_CSV  "dataset_id_ascending(100 sampled).csv"
#define FULL_CSV     "dataset_id_ascending (1).csv"     /* 분석용 전체 데이터 */
#define MAX_STUDENTS 40000
#define EMPTY        (-1)

#ifndef SEARCHES
#define SEARCHES     1000000   /* 실험 3: 같은 학번을 검색하는 횟수 (두 방법 동일) */
#endif
#ifndef SEED
#define SEED         20261109u /* 실험 3의 학번 선택에 쓰는 고정 시드 -> 결과 재현 가능 */
#endif

typedef struct {
    int  id;
    char name[32];
    char gender;
    int  kor, eng, math;
    int  total;
} Student;

/* 슬롯: 키(학번)와 학생 배열에서의 위치. 비어 있으면 id == EMPTY */
typedef struct {
    int id;
    int idx;
} Slot;

typedef int (*HashFn)(int key, int m);

typedef struct {
    int   m, s, cap;
    Slot *slot;
    HashFn h;
} HashTable;

/* 삽입 통계 */
typedef struct {
    int collisions;   /* 다른 키가 들어 있는 슬롯을 만난 총횟수 */
    int max_probe;    /* 한 번의 삽입에서 확인한 슬롯 수의 최댓값 */
    int total_probe;  /* 모든 삽입에서 확인한 슬롯 수의 합 */
    int failed;       /* 테이블이 가득 차서 넣지 못한 키 수 */
} InsertStat;

/* ====================== 해시 함수 ====================== */

/* 제산법: id mod m */
static int hash_division(int key, int m)
{
    return key % m;
}

/*
 * 중간 제곱법: 키를 제곱하고 가운데 4자리를 꺼낸 뒤 mod m 으로 버킷 범위에 맞춘다.
 * 학번은 6자리(100001 ~ 132033)라 제곱은 11자리(10,000,200,001 ~ 17,432,713,089)다.
 * 11자리 중 오른쪽 3자리와 왼쪽 4자리를 버리고 가운데 4자리를 쓴다: (key^2 / 1000) % 10000
 *   예) 100141^2 = 1002 8219 881 -> 가운데 4자리 8219 -> 8219 % m
 */
static int hash_mid_square(int key, int m)
{
    long long sq = (long long)key * key;
    int mid = (int)((sq / 1000) % 10000);
    return mid % m;
}

/*
 * 폴딩법(이동 폴딩, shift folding): 6자리 학번을 2자리씩 세 부분으로 나누어 더한 뒤 mod m.
 *   예) 100141 -> 10 + 01 + 41 = 52 -> 52 % m
 */
static int hash_folding(int key, int m)
{
    int a = key / 10000;          /* 앞 2자리 */
    int b = (key / 100) % 100;    /* 가운데 2자리 */
    int c = key % 100;            /* 끝 2자리 */
    return (a + b + c) % m;
}

/* ====================== 해시 테이블 ====================== */

static void table_init(HashTable *t, int m, int s, HashFn h)
{
    int i;
    t->m = m;
    t->s = s;
    t->cap = m * s;
    t->h = h;
    t->slot = (Slot *)malloc((size_t)t->cap * sizeof *t->slot);
    if (t->slot == NULL) {
        fprintf(stderr, "Out of memory\n");
        exit(1);
    }
    for (i = 0; i < t->cap; i++) {
        t->slot[i].id = EMPTY;
        t->slot[i].idx = -1;
    }
}

static void table_free(HashTable *t)
{
    free(t->slot);
    t->slot = NULL;
}

/* 삽입: 시작 버킷의 첫 슬롯부터 빈 슬롯을 찾을 때까지 한 칸씩 이동 (끝에서 처음으로) */
static void table_insert(HashTable *t, int key, int idx, InsertStat *st)
{
    int p = t->h(key, t->m) * t->s;
    int probe;
    for (probe = 1; probe <= t->cap; probe++) {
        if (t->slot[p].id == EMPTY) {
            t->slot[p].id = key;
            t->slot[p].idx = idx;
            st->total_probe += probe;
            if (probe > st->max_probe) st->max_probe = probe;
            return;
        }
        st->collisions++;                   /* 다른 키가 저장된 슬롯을 만남 */
        p = (p + 1) % t->cap;
    }
    st->failed++;                           /* 테이블이 가득 참 */
}

/* 키 배열을 주어진 순서대로 모두 넣고 통계를 돌려준다 */
static InsertStat build_table(HashTable *t, const int *keys, int n)
{
    InsertStat st = { 0, 0, 0, 0 };
    int i;
    for (i = 0; i < n; i++)
        table_insert(t, keys[i], i, &st);
    return st;
}

/*
 * 해시 검색: 삽입과 같은 순서로 확인한다.
 * 키를 찾으면 학생 위치, 빈 슬롯을 만나거나 테이블을 한 바퀴 돌면 -1 (검색 실패).
 * probes 가 NULL 이 아니면 확인한 슬롯 수를 기록한다.
 */
static NOINLINE int hash_search(const HashTable *t, int key, int *probes)
{
    int p = t->h(key, t->m) * t->s;
    int k;
    for (k = 1; k <= t->cap; k++) {
        if (t->slot[p].id == key) {
            if (probes) *probes = k;
            return t->slot[p].idx;
        }
        if (t->slot[p].id == EMPTY) break;
        p = (p + 1) % t->cap;
    }
    if (probes) *probes = k;
    return -1;
}

/* 이진 탐색: 학번 오름차순 배열에서 위치를 찾는다. 없으면 -1 */
static NOINLINE int binary_search(const Student *a, int n, int key, int *cmps)
{
    int lo = 0, hi = n - 1, c = 0;
    while (lo <= hi) {
        int mid = lo + (hi - lo) / 2;
        c++;
        if (a[mid].id == key) {
            if (cmps) *cmps = c;
            return mid;
        }
        if (a[mid].id < key) lo = mid + 1;
        else                 hi = mid - 1;
    }
    if (cmps) *cmps = c;
    return -1;
}

/* ====================== 데이터 읽기 ====================== */

static int load_csv(const char *path, Student *arr, int max_n)
{
    FILE *fp = fopen(path, "r");
    char line[256];
    int n = 0;

    if (fp == NULL) return -1;
    if (fgets(line, sizeof line, fp) == NULL) {    /* 헤더 */
        fclose(fp);
        return 0;
    }
    while (n < max_n && fgets(line, sizeof line, fp) != NULL) {
        Student st;
        if (sscanf(line, "%d,%31[^,],%c,%d,%d,%d",
                   &st.id, st.name, &st.gender, &st.kor, &st.eng, &st.math) != 6)
            continue;
        st.total = st.kor + st.eng + st.math;
        arr[n++] = st;
    }
    fclose(fp);
    return n;
}

static int by_id(const void *a, const void *b)
{
    int x = ((const Student *)a)->id, y = ((const Student *)b)->id;
    return (x > y) - (x < y);
}

static int is_prime(int x)
{
    int d;
    if (x < 2) return 0;
    for (d = 2; d * d <= x; d++)
        if (x % d == 0) return 0;
    return 1;
}

/* ====================== 시간 측정 ====================== */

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

/* 최적화로 반복 검색이 사라지지 않게 하는 값 */
static volatile long long g_sink = 0;
static volatile int g_key = 0;   /* 반복마다 다시 읽게 해서 검색이 루프 밖으로 빠지지 않게 함 */

/* ====================== 출력 도우미 ====================== */

static void print_student(const char *method, const Student *p, int steps, const char *unit)
{
    if (p == NULL) {
        printf("  %-14s: not found (%d %s)\n", method, steps, unit);
        return;
    }
    printf("  %-14s: ID %d  %-10s KOR %3d  ENG %3d  MATH %3d  TOTAL %3d  (%d %s)\n",
           method, p->id, p->name, p->kor, p->eng, p->math, p->total, steps, unit);
}

/* 버킷별 해시 키 개수 (실제 저장 위치가 아니라 해시 함수가 고른 시작 버킷 기준) */
static void bucket_counts(HashFn h, int m, const int *keys, int n, int *cnt)
{
    int i;
    for (i = 0; i < m; i++) cnt[i] = 0;
    for (i = 0; i < n; i++) cnt[h(keys[i], m)]++;
}

static void print_distribution(const char *name, HashFn h, int m, int s,
                               const int *keys, int n)
{
    int *cnt = (int *)malloc((size_t)m * sizeof *cnt);
    int hist[16] = { 0 };
    int i, maxc = 0, over = 0;
    double mean = (double)n / m, var = 0.0;

    bucket_counts(h, m, keys, n, cnt);
    for (i = 0; i < m; i++) {
        int c = cnt[i];
        if (c > maxc) maxc = c;
        if (c > s) over += c - s;           /* 자기 버킷에 다 못 들어가는 키 수 */
        hist[c < 15 ? c : 15]++;
        var += (c - mean) * (c - mean);
    }
    var /= m;

    printf("%s : keys per bucket (bucket 0 ~ %d)\n", name, m - 1);
    for (i = 0; i < m; i++) {
        if (i % 20 == 0) printf("  %3d-%3d |", i, (i + 19 < m ? i + 19 : m - 1));
        printf("%2d", cnt[i]);
        if (i % 20 == 19 || i == m - 1) printf("\n");
    }
    printf("  Buckets with k keys :");
    for (i = 0; i <= maxc; i++) printf("  k=%d:%d", i, hist[i]);
    printf("\n");
    printf("  Used buckets %d / %d, empty %d, max keys in a bucket %d, "
           "variance %.2f, keys over s=%d : %d\n\n",
           m - hist[0], m, hist[0], maxc, var, s, over);
    free(cnt);
}

#ifdef ANALYSIS
/* ====================== 분석용: 여러 표본에서 평균 ====================== */
/* 난수열 두 개: 표본 추출용(samp_state), 이상적인 무작위 해시용(hash_state) */
static unsigned int samp_state = SEED, hash_state = 12345u;
static unsigned int xorshift32(unsigned int *st)
{
    unsigned int x = *st;
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return *st = x;
}

/* 이상적인 해시와 비교하기 위한 함수: 키와 무관하게 무작위 버킷 */
static int hash_random(int key, int m)
{
    (void)key;
    return (int)(xorshift32(&hash_state) % (unsigned int)m);
}

static int cmp_int(const void *a, const void *b)
{
    int x = *(const int *)a, y = *(const int *)b;
    return (x > y) - (x < y);
}

static void analysis(void)
{
    static Student all[MAX_STUDENTS];
    static int pool[MAX_STUDENTS];
    int n_all = load_csv(FULL_CSV, all, MAX_STUDENTS);
    const int R = 2000, N = 100;
    const struct { int m, s; } cfg[] = { { 101, 2 }, { 100, 2 } };
    const char *names[4] = { "Division", "Mid-Square", "Folding", "Random(ideal)" };
    HashFn fns[4] = { hash_division, hash_mid_square, hash_folding, hash_random };
    int c, f, r, i;

    printf("\n===== ANALYSIS =====\n");
    if (n_all <= N) {
        printf("Full data file \"%s\" not found - analysis skipped\n", FULL_CSV);
        return;
    }
    printf("[A1] %d random samples of %d students from the full data (%d students),\n"
           "     each inserted in ID-ascending order (same as the given file)\n",
           R, N, n_all);
    printf("  m    s   Method          Avg.Collisions  Avg.MaxProbe  Min  Max\n");
    for (c = 0; c < 2; c++) {
        for (f = 0; f < 4; f++) {
            long long sum_c = 0, sum_p = 0;
            int mn = 1 << 30, mx = 0;
            samp_state = SEED;               /* 모든 방법과 m이 같은 2000개 표본을 쓰도록 */
            for (r = 0; r < R; r++) {
                int keys[100];
                HashTable t;
                InsertStat st;
                for (i = 0; i < n_all; i++) pool[i] = i;
                for (i = 0; i < N; i++) {    /* 부분 Fisher-Yates 로 100명 뽑기 */
                    int j = i + (int)(xorshift32(&samp_state) % (unsigned int)(n_all - i));
                    int tmp = pool[i]; pool[i] = pool[j]; pool[j] = tmp;
                    keys[i] = all[pool[i]].id;
                }
                qsort(keys, N, sizeof keys[0], cmp_int);
                table_init(&t, cfg[c].m, cfg[c].s, fns[f]);
                st = build_table(&t, keys, N);
                table_free(&t);
                sum_c += st.collisions;
                sum_p += st.max_probe;
                if (st.collisions < mn) mn = st.collisions;
                if (st.collisions > mx) mx = st.collisions;
            }
            printf("  %-4d %-4d %-15s %14.2f  %12.2f  %3d  %3d\n", cfg[c].m, cfg[c].s,
                   names[f], (double)sum_c / R, (double)sum_p / R, mn, mx);
        }
    }
}
#endif

/* ====================== main ====================== */

int main(int argc, char *argv[])
{
    static Student stu[MAX_STUDENTS];     /* 파일 순서 그대로 (삽입 순서) */
    static Student sorted[MAX_STUDENTS];  /* 학번 오름차순 (이진 탐색용) */
    static int keys[MAX_STUDENTS];
    const char *path = argc > 1 ? argv[1] : DEFAULT_CSV;
    int n, i, f;

    /* 실험 1: 소수 / 소수가 아닌 m 쌍. 첫 쌍이 과제 예시, 나머지는 추가 비교 */
    const struct { int m, s; } pairs[][2] = {
        { { 101, 2 }, { 100, 2 } },
        { {  53, 4 }, {  50, 4 } },
        { { 211, 1 }, { 200, 1 } },
    };
    const int n_pairs = (int)(sizeof pairs / sizeof pairs[0]);

    /* 실험 2: 세 해시 함수에 공통으로 쓰는 m, s */
    const int M2 = 101, S2 = 2;
    const char *fname[3] = { "Division", "Mid-Square", "Folding" };
    HashFn fns[3] = { hash_division, hash_mid_square, hash_folding };

    n = load_csv(path, stu, MAX_STUDENTS);
    if (n < 0) {
        fprintf(stderr, "Cannot open file: %s\n", path);
        return 1;
    }
    if (n == 0) {
        fprintf(stderr, "No student data\n");
        return 1;
    }
    for (i = 0; i < n; i++) keys[i] = stu[i].id;
    printf("Data : %s\n", path);
    printf("Students : %d   ID range : %d ~ %d   (inserted in file order)\n\n",
           n, stu[0].id, stu[n - 1].id);

    /* ================= Experiment 1 ================= */
    printf("[Experiment 1] Prime vs Non-Prime (hash = id mod m, linear probing)\n\n");
    printf("m     s     Capacity     Collisions    Max Probe    Prime\n");
    printf("-----------------------------------------------------------\n");
    for (i = 0; i < n_pairs; i++) {
        int j;
        for (j = 0; j < 2; j++) {
            HashTable t;
            InsertStat st;
            table_init(&t, pairs[i][j].m, pairs[i][j].s, hash_division);
            st = build_table(&t, keys, n);
            printf("%-5d %-5d %6d       %8d      %7d      %s%s\n",
                   t.m, t.s, t.cap, st.collisions, st.max_probe,
                   is_prime(t.m) ? "Yes" : "No",
                   st.failed ? "  (table full!)" : "");
            table_free(&t);
        }
        if (i == 0 && n_pairs > 1)
            printf("- - - - - - - - - - - - - (additional pairs) - - - - - - -\n");
    }
    printf("\n");
    print_distribution("m = 101 (prime)    ", hash_division, 101, 2, keys, n);
    print_distribution("m = 100 (non-prime)", hash_division, 100, 2, keys, n);

    /*
     * 실험 1-B: 일정한 간격을 가진 키 (CSV가 아닌 인공 키)
     * 학번이 d 간격으로 부여된 경우(100000, 100000+d, ...)에 m의 소수 여부가 미치는 영향
     */
    {
        const int strides[] = { 1, 2, 4, 5, 10, 20, 25, 50 };
        const int ns = (int)(sizeof strides / sizeof strides[0]);
        int syn[100], k;
        printf("[Experiment 1-B] Patterned keys (synthetic, not CSV): "
               "100 keys = 100000 + d*i, s = 2\n\n");
        printf("Stride d   m=101 Collisions  Buckets used    m=100 Collisions  Buckets used\n");
        printf("--------------------------------------------------------------------------\n");
        for (k = 0; k < ns; k++) {
            int mm[2] = { 101, 100 }, c, j;
            printf("%-10d", strides[k]);
            for (j = 0; j < 100; j++) syn[j] = 100000 + strides[k] * j;
            for (c = 0; c < 2; c++) {
                HashTable t;
                InsertStat st;
                int cnt[101], used = 0, b;
                table_init(&t, mm[c], 2, hash_division);
                st = build_table(&t, syn, 100);
                bucket_counts(hash_division, mm[c], syn, 100, cnt);
                for (b = 0; b < mm[c]; b++) if (cnt[b] > 0) used++;
                printf("   %10d       %3d / %3d   ", st.collisions, used, mm[c]);
                table_free(&t);
            }
            printf("\n");
        }
        printf("\n");
    }

    /* ================= Experiment 2 ================= */
    printf("[Experiment 2] Hash Functions (m = %d, s = %d, Capacity = %d, load factor = %.3f)\n\n",
           M2, S2, M2 * S2, (double)n / (M2 * S2));
    printf("Method       Collisions    Max Probe Length    Avg Probe Length\n");
    printf("----------------------------------------------------------------\n");
    for (f = 0; f < 3; f++) {
        HashTable t;
        InsertStat st;
        table_init(&t, M2, S2, fns[f]);
        st = build_table(&t, keys, n);
        printf("%-12s %6d %18d %19.2f\n", fname[f], st.collisions, st.max_probe,
               (double)st.total_probe / n);
        table_free(&t);
    }
    printf("\n* Bucket key distribution (start bucket chosen by each hash function)\n\n");
    for (f = 0; f < 3; f++)
        print_distribution(fname[f], fns[f], M2, S2, keys, n);
    {
        double e0 = 0.0, p = 1.0;
        for (i = 0; i < n; i++) p *= 1.0 - 1.0 / M2;
        e0 = M2 * p;
        printf("  (Reference: if %d keys were spread completely at random over %d buckets,\n"
               "   about %.1f buckets would be empty on average)\n\n", n, M2, e0);
    }

    /* ================= Experiment 3 ================= */
    {
        HashTable t;
        InsertStat st;
        int pick, key, hp = 0, bc = 0, hi, bi, r;
        double t0, th, tb;

        memcpy(sorted, stu, (size_t)n * sizeof *stu);
        qsort(sorted, (size_t)n, sizeof *sorted, by_id);   /* 최초 정렬: 측정 제외 */
        table_init(&t, M2, S2, hash_division);             /* 테이블 구축: 측정 제외 */
        st = build_table(&t, keys, n);
        (void)st;

        srand(SEED);
        pick = rand() % n;
        key = stu[pick].id;

        printf("[Experiment 3] Search Performance\n\n");
        printf("Hash table : Division, m = %d, s = %d (same as Experiment 2)\n", M2, S2);
        printf("Search key : ID %d (chosen at random, seed %u)\n", key, (unsigned)SEED);
        hi = hash_search(&t, key, &hp);
        bi = binary_search(sorted, n, key, &bc);
        print_student("Hash Search", hi >= 0 ? &stu[hi] : NULL, hp, "slots checked");
        print_student("Binary Search", bi >= 0 ? &sorted[bi] : NULL, bc, "comparisons");
        printf("\n");

        /* 워밍업 (측정 제외) */
        g_key = key;
        for (r = 0; r < SEARCHES / 10; r++) {
            g_sink += hash_search(&t, g_key, NULL);
            g_sink += binary_search(sorted, n, g_key, NULL);
        }

        t0 = now_sec();
        for (r = 0; r < SEARCHES; r++)
            g_sink += hash_search(&t, g_key, NULL);
        th = now_sec() - t0;

        t0 = now_sec();
        for (r = 0; r < SEARCHES; r++)
            g_sink += binary_search(sorted, n, g_key, NULL);
        tb = now_sec() - t0;

        printf("Searches : %d\n\n", SEARCHES);
        printf("Method           Total Time     Average Time\n");
        printf("------------------------------------------------\n");
        printf("Hash Search      %8.3f ms     %8.2f ns\n", th * 1e3, th * 1e9 / SEARCHES);
        printf("Binary Search    %8.3f ms     %8.2f ns\n\n", tb * 1e3, tb * 1e9 / SEARCHES);

        /* 추가: 100명 전체 학번을 번갈아 검색 (키 선택에 따른 차이를 보기 위함) */
        {
            long long hp_sum = 0, bc_sum = 0;
            int sum_dummy = 0;
            for (i = 0; i < n; i++) {
                int a = 0, b = 0;
                sum_dummy += hash_search(&t, keys[i], &a) + binary_search(sorted, n, keys[i], &b);
                hp_sum += a;
                bc_sum += b;
            }
            g_sink += sum_dummy;

            t0 = now_sec();
            for (r = 0; r < SEARCHES; r++) {
                g_key = keys[r % n];
                g_sink += hash_search(&t, g_key, NULL);
            }
            th = now_sec() - t0;
            t0 = now_sec();
            for (r = 0; r < SEARCHES; r++) {
                g_key = keys[r % n];
                g_sink += binary_search(sorted, n, g_key, NULL);
            }
            tb = now_sec() - t0;

            printf("Additional : all %d IDs searched in turn (%d searches in total)\n", n, SEARCHES);
            printf("Method           Total Time     Average Time    Avg slots/comparisons\n");
            printf("---------------------------------------------------------------------\n");
            printf("Hash Search      %8.3f ms     %8.2f ns     %8.2f slots\n",
                   th * 1e3, th * 1e9 / SEARCHES, (double)hp_sum / n);
            printf("Binary Search    %8.3f ms     %8.2f ns     %8.2f comparisons\n\n",
                   tb * 1e3, tb * 1e9 / SEARCHES, (double)bc_sum / n);
        }

        /* 명령행으로 받은 학번 검색 (검색 실패 예시 포함) */
        if (argc > 2) {
            printf("Search by command line\n");
            for (i = 2; i < argc; i++) {
                int id = atoi(argv[i]);
                hi = hash_search(&t, id, &hp);
                bi = binary_search(sorted, n, id, &bc);
                printf(" ID %d\n", id);
                print_student("Hash Search", hi >= 0 ? &stu[hi] : NULL, hp, "slots checked");
                print_student("Binary Search", bi >= 0 ? &sorted[bi] : NULL, bc, "comparisons");
            }
            printf("\n");
        } else {
            int miss = 100000;                  /* 데이터에 없는 학번 */
            printf("Search failure example (ID %d is not in the data)\n", miss);
            hi = hash_search(&t, miss, &hp);
            bi = binary_search(sorted, n, miss, &bc);
            print_student("Hash Search", hi >= 0 ? &stu[hi] : NULL, hp, "slots checked");
            print_student("Binary Search", bi >= 0 ? &sorted[bi] : NULL, bc, "comparisons");
            printf("\n");
        }
        table_free(&t);
    }

#ifdef ANALYSIS
    analysis();
#endif
    return 0;
}
