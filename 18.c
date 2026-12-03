#ifdef _WIN32
#define _CRT_SECURE_NO_WARNINGS
#include <windows.h>
#define NOINLINE __declspec(noinline)
#else
#define _POSIX_C_SOURCE 200809L
#define NOINLINE __attribute__((noinline))
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>

#define STUDENT_COUNT 100
#define METHOD_COUNT 3
#define BUCKETS 101
#define SLOTS 2
#define DEFAULT_SEARCHES 1000000ULL
#define BATCH_COUNT 10

typedef struct {
    long id;
    char name[128];
    char gender[16];
    int korean;
    int english;
    int math;
    int total;
} Student;

typedef struct {
    int occupied;
    Student student;
} Slot;

typedef struct {
    size_t m;
    size_t s;
    size_t capacity;
    int method;
    Slot *slots;
    size_t *distribution;
    unsigned long long collisions;
    size_t max_probe;
} HashTable;

static volatile uint64_t checksum;
static volatile long benchmark_key;
static const char *method_names[METHOD_COUNT] = {"Division", "Mid-Square", "Folding"};

static void fail(const char *message) {
    fprintf(stderr, "%s\n", message);
    exit(EXIT_FAILURE);
}

static double now_ns(void) {
#ifdef _WIN32
    static LARGE_INTEGER frequency;
    static LARGE_INTEGER origin;
    LARGE_INTEGER counter;
    if (frequency.QuadPart == 0) {
        if (!QueryPerformanceFrequency(&frequency) || !QueryPerformanceCounter(&origin)) {
            fail("High resolution timer is unavailable.");
        }
    }
    if (!QueryPerformanceCounter(&counter)) fail("Timer failed.");
    return (double)(counter.QuadPart - origin.QuadPart) * 1000000000.0 / (double)frequency.QuadPart;
#else
    struct timespec value;
    if (clock_gettime(CLOCK_MONOTONIC, &value) != 0) fail("Timer failed.");
    return (double)value.tv_sec * 1000000000.0 + (double)value.tv_nsec;
#endif
}

static size_t hash_bucket(long id, size_t m, int method) {
    uint64_t key = (uint64_t)id;
    if (method == 0) return (size_t)(key % m);
    if (method == 1) {
        uint64_t square = key * key;
        uint64_t temp = square;
        unsigned int digits = 1;
        while (temp >= 10) {
            temp /= 10;
            digits++;
        }
        unsigned int right = digits > 3 ? (digits - 3) / 2 : 0;
        while (right > 0) {
            square /= 10;
            right--;
        }
        return (size_t)((square % 1000) % m);
    }
    uint64_t sum = 0;
    do {
        sum += key % 100;
        key /= 100;
    } while (key != 0);
    return (size_t)(sum % m);
}

static void init_table(HashTable *table, size_t m, size_t s, int method) {
    memset(table, 0, sizeof(*table));
    table->m = m;
    table->s = s;
    table->capacity = m * s;
    table->method = method;
    table->slots = (Slot *)calloc(table->capacity, sizeof(Slot));
    table->distribution = (size_t *)calloc(m, sizeof(size_t));
    if (table->slots == NULL || table->distribution == NULL) fail("Allocation failed.");
}

static void free_table(HashTable *table) {
    free(table->slots);
    free(table->distribution);
}

static int insert_student(HashTable *table, const Student *student) {
    size_t bucket = hash_bucket(student->id, table->m, table->method);
    size_t start = bucket * table->s;
    table->distribution[bucket]++;
    for (size_t step = 0; step < table->capacity; step++) {
        size_t position = (start + step) % table->capacity;
        Slot *slot = &table->slots[position];
        if (!slot->occupied) {
            slot->student = *student;
            slot->occupied = 1;
            if (step + 1 > table->max_probe) table->max_probe = step + 1;
            return 1;
        }
        if (slot->student.id == student->id) fail("Duplicate ID.");
        table->collisions++;
    }
    return 0;
}

static void build_table(HashTable *table, const Student *students, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (!insert_student(table, &students[i])) fail("Hash table is full.");
    }
}

static NOINLINE const Student *hash_search(const HashTable *table, long id) {
    size_t start = hash_bucket(id, table->m, table->method) * table->s;
    for (size_t step = 0; step < table->capacity; step++) {
        size_t position = (start + step) % table->capacity;
        const Slot *slot = &table->slots[position];
        if (!slot->occupied) return NULL;
        if (slot->student.id == id) return &slot->student;
    }
    return NULL;
}

static NOINLINE const Student *binary_search(const Student *students, size_t n, long id) {
    size_t low = 0;
    size_t high = n;
    while (low < high) {
        size_t middle = low + (high - low) / 2;
        if (students[middle].id == id) return &students[middle];
        if (students[middle].id < id) low = middle + 1;
        else high = middle;
    }
    return NULL;
}

static int compare_ids(const void *left, const void *right) {
    const Student *a = (const Student *)left;
    const Student *b = (const Student *)right;
    return (a->id > b->id) - (a->id < b->id);
}

static void read_students(const char *path, Student *students) {
    FILE *file = fopen(path, "r");
    if (file == NULL) {
        fprintf(stderr, "Cannot open CSV: %s\nPlace students.csv in the project folder or pass the full path.\n", path);
        exit(EXIT_FAILURE);
    }
    char line[2048];
    size_t count = 0;
    if (fgets(line, sizeof(line), file) == NULL) fail("Empty CSV.");
    while (fgets(line, sizeof(line), file) != NULL) {
        if (line[0] == '\n' || line[0] == '\r') continue;
        if (count >= STUDENT_COUNT) fail("Expected exactly 100 students.");
        Student student;
        if (sscanf(line, "%ld,%127[^,],%15[^,],%d,%d,%d", &student.id, student.name, student.gender, &student.korean, &student.english, &student.math) != 6) fail("Invalid CSV row.");
        if (student.id <= 0 || student.id > 999999 || student.korean < 0 || student.korean > 100 || student.english < 0 || student.english > 100 || student.math < 0 || student.math > 100) fail("ID or grade out of range.");
        for (size_t i = 0; i < count; i++) {
            if (students[i].id == student.id) fail("Duplicate ID in CSV.");
        }
        student.total = student.korean + student.english + student.math;
        students[count++] = student;
    }
    fclose(file);
    if (count != STUDENT_COUNT) fail("Expected exactly 100 students.");
}

static void print_student(const Student *student) {
    if (student == NULL) {
        printf("Not found.\n");
        return;
    }
    printf("ID: %ld, Name: %s, Korean: %d, English: %d, Math: %d, Total: %d\n", student->id, student->name, student->korean, student->english, student->math, student->total);
}

static uint32_t random32(uint32_t *state) {
    *state ^= *state << 13;
    *state ^= *state >> 17;
    *state ^= *state << 5;
    return *state;
}

static double run_batch(int method, const HashTable *table, const Student *sorted, unsigned long long repetitions) {
    uint64_t sum = 0;
    double begin = now_ns();
    if (method == 0) {
        for (unsigned long long i = 0; i < repetitions; i++) {
            const Student *result = hash_search(table, benchmark_key);
            if (result != NULL) sum += (uint64_t)result->id + (uint64_t)result->total;
        }
    } else {
        for (unsigned long long i = 0; i < repetitions; i++) {
            const Student *result = binary_search(sorted, STUDENT_COUNT, benchmark_key);
            if (result != NULL) sum += (uint64_t)result->id + (uint64_t)result->total;
        }
    }
    double elapsed = now_ns() - begin;
    checksum += sum;
    return elapsed;
}

static void validate(const HashTable *tables, const Student *students, const Student *sorted) {
    for (size_t i = 0; i < STUDENT_COUNT; i++) {
        for (int method = 0; method < METHOD_COUNT; method++) {
            const Student *found = hash_search(&tables[method], students[i].id);
            if (found == NULL || found->id != students[i].id || found->total != students[i].total || strcmp(found->name, students[i].name) != 0) fail("Hash search validation failed.");
        }
        const Student *found = binary_search(sorted, STUDENT_COUNT, students[i].id);
        if (found == NULL || found->total != students[i].total) fail("Binary search validation failed.");
    }
    for (int method = 0; method < METHOD_COUNT; method++) {
        if (hash_search(&tables[method], 0) != NULL || hash_search(&tables[method], 999999) != NULL) fail("Missing-key validation failed.");
    }
}

int main(int argc, char **argv) {
    const char *path = argc > 1 ? argv[1] : "students.csv";
    unsigned long long searches = DEFAULT_SEARCHES;
    if (argc > 2) {
        char *end;
        errno = 0;
        if (argv[2][0] == '-') fail("Search count must be positive.");
        searches = strtoull(argv[2], &end, 10);
        if (errno != 0 || *end != '\0' || searches < BATCH_COUNT || searches > 1000000000ULL) fail("Search count must be between 10 and 1000000000.");
    }
    Student students[STUDENT_COUNT];
    Student sorted[STUDENT_COUNT];
    read_students(path, students);
    memcpy(sorted, students, sizeof(students));
    qsort(sorted, STUDENT_COUNT, sizeof(Student), compare_ids);
    HashTable tables[METHOD_COUNT];
    for (int method = 0; method < METHOD_COUNT; method++) {
        init_table(&tables[method], BUCKETS, SLOTS, method);
        build_table(&tables[method], students, STUDENT_COUNT);
    }
    HashTable nonprime;
    init_table(&nonprime, 100, SLOTS, 0);
    build_table(&nonprime, students, STUDENT_COUNT);
    validate(tables, students, sorted);
    for (size_t i = 0; i < STUDENT_COUNT; i++) {
        if (hash_search(&nonprime, students[i].id) == NULL) fail("Non-prime validation failed.");
    }
    printf("Students: %d\nInsertion order: CSV row order\n\n", STUDENT_COUNT);
    printf("[Experiment 1] Prime vs Non-Prime\n\n");
    printf("m     s     Capacity     Collisions\n-----------------------------------\n");
    printf("%-5zu %-5zu %-12zu %llu\n", tables[0].m, tables[0].s, tables[0].capacity, tables[0].collisions);
    printf("%-5zu %-5zu %-12zu %llu\n", nonprime.m, nonprime.s, nonprime.capacity, nonprime.collisions);
    printf("\n[Experiment 2] Hash Functions\nm=%d, s=%d, capacity=%d\n\n", BUCKETS, SLOTS, BUCKETS * SLOTS);
    printf("Method           Collisions    Max Probe Length    Used Buckets    Max Keys/Bucket\n-------------------------------------------------------------------------------\n");
    for (int method = 0; method < METHOD_COUNT; method++) {
        size_t used = 0;
        size_t maximum = 0;
        for (size_t bucket = 0; bucket < BUCKETS; bucket++) {
            if (tables[method].distribution[bucket] != 0) used++;
            if (tables[method].distribution[bucket] > maximum) maximum = tables[method].distribution[bucket];
        }
        printf("%-16s %-13llu %-19zu %-15zu %zu\n", method_names[method], tables[method].collisions, tables[method].max_probe, used, maximum);
    }
    printf("\nInitial bucket key distribution (before probing)\nBucket    Division    Mid-Square    Folding\n------------------------------------------\n");
    for (size_t bucket = 0; bucket < BUCKETS; bucket++) {
        printf("%-9zu %-11zu %-13zu %zu\n", bucket, tables[0].distribution[bucket], tables[1].distribution[bucket], tables[2].distribution[bucket]);
    }
    uint32_t state = 20261203U;
    size_t selected = random32(&state) % STUDENT_COUNT;
    long selected_id = students[selected].id;
    benchmark_key = selected_id;
    printf("\n[Experiment 3] Search Performance\n");
    printf("Searches : %llu per method\nTarget ID: %ld (CSV row %zu, header excluded)\nHash method: Division, m=%d, s=%d\n", searches, selected_id, selected + 1, BUCKETS, SLOTS);
    printf("Seed: 20261203, batches: %d, warmup: 10000 per method\n", BATCH_COUNT);
    printf("Hash result: ");
    print_student(hash_search(&tables[0], selected_id));
    printf("Binary result: ");
    print_student(binary_search(sorted, STUDENT_COUNT, selected_id));
    run_batch(0, &tables[0], sorted, 10000);
    run_batch(1, &tables[0], sorted, 10000);
    double elapsed[2] = {0, 0};
    for (unsigned int batch = 0; batch < BATCH_COUNT; batch++) {
        unsigned long long count = searches / BATCH_COUNT + (batch < searches % BATCH_COUNT ? 1 : 0);
        int first = (int)(batch % 2);
        elapsed[first] += run_batch(first, &tables[0], sorted, count);
        elapsed[1 - first] += run_batch(1 - first, &tables[0], sorted, count);
    }
    printf("\nMethod           Total Time(ms)    Average Time(ns)\n---------------------------------------------------\n");
    printf("Hash Search      %-17.6f %.6f\n", elapsed[0] / 1000000.0, elapsed[0] / (double)searches);
    printf("Binary Search    %-17.6f %.6f\n", elapsed[1] / 1000000.0, elapsed[1] / (double)searches);
    printf("\nValidation: PASS\nChecksum: %llu\n", (unsigned long long)checksum);
    if (argc > 3) {
        char *end;
        errno = 0;
        long id = strtol(argv[3], &end, 10);
        if (errno != 0 || *end != '\0' || id < 1 || id > 999999) fail("Invalid query ID.");
        printf("\nAdditional hash search: ");
        print_student(hash_search(&tables[0], id));
    }
    free_table(&nonprime);
    for (int method = 0; method < METHOD_COUNT; method++) free_table(&tables[method]);
    return 0;
}
