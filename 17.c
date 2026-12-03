#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#else
#define _POSIX_C_SOURCE 200809L
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <limits.h>
#include <time.h>

typedef struct { long id; char name[256]; char gender[32]; int korean, english, math, total; } Student;
typedef struct { size_t begin, end; int maximum; } Index;
typedef struct { size_t first, end; } Result;
typedef struct { double comparisons[2], ns[2]; size_t queries[2]; } Stats;
static Result make_result(size_t first, size_t end) {
    Result r;
    r.first = first;
    r.end = end;
    return r;
}
static Index make_index(size_t begin, size_t end, int maximum) {
    Index item;
    item.begin = begin;
    item.end = end;
    item.maximum = maximum;
    return item;
}
static volatile uint64_t sink;
static unsigned long long comparisons;
static int counting;
static int compare(int a, int b) {
    if (counting) comparisons++;
    if (a < b) return -1;
    if (counting) comparisons++;
    if (a > b) return 1;
    return 0;
}
static double now_ns(void) {
#ifdef _WIN32
    static LARGE_INTEGER frequency;
    static LARGE_INTEGER origin;
    LARGE_INTEGER counter;
    if (!frequency.QuadPart) {
        if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&origin)) {
            fprintf(stderr, "High resolution timer unavailable\n"); exit(1);
        }
    }
    if (!QueryPerformanceCounter(&counter)) {
        fprintf(stderr, "High resolution timer failed\n"); exit(1);
    }
    return (double)(counter.QuadPart - origin.QuadPart) * 1e9 / (double)frequency.QuadPart;
#else
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) { perror("clock_gettime"); exit(1); }
    return (double)t.tv_sec * 1e9 + t.tv_nsec;
#endif
}
static void *allocate(size_t n) {
    void *p = malloc(n);
    if (!p) { fprintf(stderr, "Allocation failed\n"); exit(1); }
    return p;
}
static int sort_students(const void *x, const void *y) {
    const Student *a = (const Student *)x, *b = (const Student *)y;
    if (a->total != b->total) return (a->total > b->total) - (a->total < b->total);
    return (a->id > b->id) - (a->id < b->id);
}
static Student *load(const char *path, size_t *n) {
    FILE *f = fopen(path, "r");
    if (!f) { perror(path); exit(1); }
    size_t capacity = 1024;
    Student *a = (Student *)allocate(capacity * sizeof(*a));
    char line[4096];
    *n = 0;
    if (!fgets(line, sizeof(line), f)) { fprintf(stderr, "Empty CSV\n"); exit(1); }
    while (fgets(line, sizeof(line), f)) {
        Student s;
        if (line[0] == '\n' || line[0] == '\r') continue;
        if (sscanf(line, "%ld,%255[^,],%31[^,],%d,%d,%d", &s.id, s.name, s.gender, &s.korean, &s.english, &s.math) != 6 || s.korean < 0 || s.korean > 100 || s.english < 0 || s.english > 100 || s.math < 0 || s.math > 100) {
            fprintf(stderr, "Invalid CSV row %zu\n", *n + 2); exit(1);
        }
        s.total = s.korean + s.english + s.math;
        if (*n == capacity) {
            capacity *= 2;
            Student *p = (Student *)realloc(a, capacity * sizeof(*a));
            if (!p) { fprintf(stderr, "Allocation failed\n"); exit(1); }
            a = p;
        }
        a[(*n)++] = s;
    }
    fclose(f);
    if (!*n) { fprintf(stderr, "No students\n"); exit(1); }
    return a;
}
static Result expand(const Student *a, size_t n, size_t p, int key) {
    size_t first = p, end = p + 1;
    while (first > 0 && compare(a[first - 1].total, key) == 0) first--;
    while (end < n && compare(a[end].total, key) == 0) end++;
    return make_result(first, end);
}
static Result binary(const Student *a, size_t n, int key) {
    size_t lo = 0, hi = n;
    while (lo < hi) {
        size_t mid = lo + (hi - lo) / 2;
        int c = compare(a[mid].total, key);
        if (!c) return expand(a, n, mid, key);
        if (c < 0) lo = mid + 1;
        else hi = mid;
    }
    return make_result(0, 0);
}
static Result interpolation(const Student *a, size_t n, int key) {
    size_t lo = 0, hi = n - 1;
    while (lo <= hi) {
        if (compare(key, a[lo].total) < 0) break;
        if (compare(key, a[hi].total) > 0) break;
        if (compare(a[lo].total, a[hi].total) == 0) return expand(a, n, lo, key);
        size_t p = lo + (size_t)((uint64_t)(key - a[lo].total) * (hi - lo) / (unsigned)(a[hi].total - a[lo].total));
        int c = compare(a[p].total, key);
        if (!c) return expand(a, n, p, key);
        if (c < 0) lo = p + 1;
        else { if (!p) break; hi = p - 1; }
    }
    return make_result(0, 0);
}
static void build_index(const Student *a, size_t n, Index *idx, size_t m) {
    for (size_t j = 0; j < m; j++) {
        size_t begin = j * n / m, end = (j + 1) * n / m;
        idx[j] = make_index(begin, end, a[end - 1].total);
    }
}
static Result indexed(const Student *a, size_t n, int key, const Index *idx, size_t m) {
    size_t j = 0;
    while (j < m && compare(idx[j].maximum, key) < 0) j++;
    if (j == m) return make_result(0, 0);
    size_t first = 0, end = 0;
    for (; j < m; j++) {
        for (size_t i = idx[j].begin; i < idx[j].end; i++) {
            int c = compare(a[i].total, key);
            if (c > 0) return make_result(first, end);
            if (!c) { if (first == end) first = i; end = i + 1; }
        }
    }
    (void)n;
    return make_result(first, end);
}
static Result search(int method, const Student *a, size_t n, int key, const Index *idx, size_t m) {
    if (method == 0) return binary(a, n, key);
    if (method == 1) return interpolation(a, n, key);
    return indexed(a, n, key, idx, m);
}
static void check(Result actual, Result expected) {
    if (actual.end - actual.first != expected.end - expected.first || (expected.end > expected.first && (actual.first != expected.first || actual.end != expected.end))) {
        fprintf(stderr, "Search validation failed\n"); exit(1);
    }
}
static uint32_t random32(uint32_t *s) {
    *s ^= *s << 13; *s ^= *s >> 17; *s ^= *s << 5; return *s;
}
static Stats measure(int method, const Student *a, size_t n, const Index *idx, size_t m, const Result *expected, int repeats) {
    Stats stats = {{0,0},{0,0},{0,0}};
    counting = 1;
    for (int key = 0; key <= 300; key++) {
        comparisons = 0;
        Result r = search(method, a, n, key, idx, m);
        check(r, expected[key]);
        int success = expected[key].end > expected[key].first;
        stats.comparisons[success] += (double)comparisons;
        stats.queries[success]++;
    }
    counting = 0;
    int keys[301];
    for (int i = 0; i <= 300; i++) keys[i] = i;
    uint32_t seed = 20261203;
    for (int pass = -3; pass < repeats; pass++) {
        for (int i = 300; i > 0; i--) {
            int j = (int)(random32(&seed) % (unsigned)(i + 1));
            int t = keys[i]; keys[i] = keys[j]; keys[j] = t;
        }
        for (int group = 0; group < 2; group++) {
            double start = now_ns();
            uint64_t value = 0;
            for (int j = 0; j <= 300; j++) {
                int key = keys[j];
                if ((expected[key].end > expected[key].first) != group) continue;
                Result r = search(method, a, n, key, idx, m);
                value += r.first + r.end;
            }
            double elapsed = now_ns() - start;
            sink += value;
            if (pass >= 0) stats.ns[group] += elapsed;
        }
    }
    for (int g = 0; g < 2; g++) {
        stats.comparisons[g] /= stats.queries[g];
        stats.ns[g] /= (double)stats.queries[g] * repeats;
    }
    return stats;
}
static double average(const Stats *s, const double *values) {
    return (values[0] * s->queries[0] + values[1] * s->queries[1]) / (s->queries[0] + s->queries[1]);
}
static void print_stats(const char *name, const Stats *s) {
    printf("%-22s %15.3f %14.3f %15.3f %14.3f %15.3f %14.3f\n", name, average(s,s->comparisons), average(s,s->ns), s->comparisons[1], s->ns[1], s->comparisons[0], s->ns[0]);
}
int main(int argc, char **argv) {
    const char *csv_path = argc > 1 ? argv[1] : "students.csv";
    int repeats = argc > 2 ? atoi(argv[2]) : 100;
    if (repeats < 1 || repeats > 100000) { fprintf(stderr, "Invalid repeats\n"); return 1; }
    size_t n;
    Student *a = load(csv_path, &n);
    double start = now_ns();
    qsort(a, n, sizeof(*a), sort_students);
    double sort_ns = now_ns() - start;
    Result expected[301] = {{0,0}};
    size_t frequencies[301] = {0};
    double sum = 0;
    for (size_t i = 0; i < n; i++) {
        int k = a[i].total;
        if (!frequencies[k]) expected[k].first = i;
        expected[k].end = i + 1;
        frequencies[k]++; sum += k;
    }
    size_t unique = 0;
    for (int k = 0; k <= 300; k++) unique += frequencies[k] > 0;
    printf("Students: %zu\nTotal: min=%d max=%d mean=%.6f unique=%zu\n", n, a[0].total, a[n-1].total, sum/n, unique);
    printf("Keys: 0..300, success=%zu, failure=%zu, repeats=%d, warmup=3\nSort time: %.3f us\n", unique, 301-unique, repeats, sort_ns/1000);
    printf("Comparison unit: evaluated score '<' or '>'; array bounds and loop controls excluded.\nTimes: ns/query; build: us/table, excludes allocation.\n\n[Experiment 1]\n");
    printf("Method                 Avg.Comparisons    Avg.Time    Success.Comp   Success.Time    Failure.Comp   Failure.Time\n");
    Stats b = measure(0,a,n,NULL,0,expected,repeats);
    Stats p = measure(1,a,n,NULL,0,expected,repeats);
    print_stats("Binary Search", &b); print_stats("Interpolation Search", &p);
    printf("\n[Experiment 2]\n");
    printf("Index Size (m)         Avg.Comparisons    Avg.Time    Success.Comp   Success.Time    Failure.Comp   Failure.Time     Build.us\n");
    size_t sizes[] = {1,5,10,20,50,75,100,125,150,175,200,250,300,400,500,750,1000,1500,2000};
    double best_time = 1e300, best_comp = 1e300;
    size_t best_m = 0, best_cm = 0;
    for (size_t s = 0; s < sizeof(sizes)/sizeof(sizes[0]); s++) {
        size_t m = sizes[s];
        if (m > n) continue;
        Index *idx = (Index *)allocate(m * sizeof(*idx));
        double t = now_ns();
        for (int r = 0; r < repeats; r++) {
            build_index(a,n,idx,m);
            sink += idx[(size_t)r % m].maximum;
        }
        double build_us = (now_ns()-t)/repeats/1000;
        Stats st = measure(2,a,n,idx,m,expected,repeats);
        char label[32]; snprintf(label,sizeof(label),"%zu",m);
        double ns = average(&st,st.ns), c = average(&st,st.comparisons);
        printf("%-22s %15.3f %14.3f %15.3f %14.3f %15.3f %14.3f %12.3f\n",label,c,ns,st.comparisons[1],st.ns[1],st.comparisons[0],st.ns[0],build_us);
        if (ns < best_time) { best_time = ns; best_m = m; }
        if (c < best_comp) { best_comp = c; best_cm = m; }
        free(idx);
    }
    printf("\nBest Index Size (time): %zu\nBest Index Size (comparisons): %zu\nValidation: PASS (all methods, all keys, every m)\n", best_m,best_cm);
    if (argc > 3) {
        int key = atoi(argv[3]);
        Result r = binary(a,n,key);
        printf("\nMatches for %d: %zu\nID,NAME,GENDER,KOREAN_GRADE,ENGLISH_GRADE,MATH_GRADE,TOTAL\n",key,r.end-r.first);
        for (size_t i = r.first; i < r.end; i++) printf("%ld,%s,%s,%d,%d,%d,%d\n",a[i].id,a[i].name,a[i].gender,a[i].korean,a[i].english,a[i].math,a[i].total);
    }
    free(a);
    return 0;
}
