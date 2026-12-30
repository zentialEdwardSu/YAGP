#ifndef YAGP_TEST_FRAMEWORK_H
#define YAGP_TEST_FRAMEWORK_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

/* Lightweight single-header test harness shared across all YAGP C test suites.
 * Provides structured assertions, per-test timing, and CWD-independent temp
 * directories under %TEMP% so tests never depend on a specific build folder. */

typedef struct TestRunner {
    int total;
    int passed;
    int failed_tests;
    int current_failures;
    int total_checks;
} TestRunner;

static TestRunner g_test;

#define CHECK(cond, ...)                                                                                               \
    do {                                                                                                               \
        ++g_test.total_checks;                                                                                         \
        if (!(cond)) {                                                                                                 \
            ++g_test.current_failures;                                                                                 \
            printf("  FAIL %s:%d: ", __FILE__, __LINE__);                                                              \
            printf(__VA_ARGS__);                                                                                       \
            printf("\n");                                                                                              \
        }                                                                                                              \
    } while (0)

#define CHECK_NEAR(actual, expected, eps, label)                                                                       \
    CHECK(fabs((double)(actual) - (double)(expected)) <= (double)(eps), "%s: got %.12g, expected %.12g", (label),      \
          (double)(actual), (double)(expected))

#define CHECK_STR_EQ(actual, expected, label)                                                                          \
    CHECK((actual) != NULL && strcmp((actual), (expected)) == 0, "%s: got '%s', expected '%s'", (label),               \
          (actual) ? (actual) : "(null)", (expected))

#define CHECK_WCS_EQ(actual, expected, label)                                                                          \
    CHECK((actual) != NULL && wcscmp((actual), (expected)) == 0, "%s: got '%ls', expected '%ls'", (label),             \
          (actual) ? (actual) : L"(null)", (expected))

static inline double test_now_ms(void)
{
    static double scale;
    if (scale == 0.0) {
        LARGE_INTEGER f;
        QueryPerformanceFrequency(&f);
        scale = f.QuadPart > 0 ? 1000.0 / (double)f.QuadPart : 1.0;
    }
    LARGE_INTEGER t;
    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * scale;
}

static inline void test_run_one(const char *name, void (*fn)(void))
{
    ++g_test.total;
    g_test.current_failures = 0;
    double t0 = test_now_ms();
    fn();
    double dt = test_now_ms() - t0;
    if (g_test.current_failures == 0) {
        ++g_test.passed;
        printf("[PASS] %-32s (%.1f ms)\n", name, dt);
    } else {
        ++g_test.failed_tests;
        printf("[FAIL] %-32s (%d failure(s), %.1f ms)\n", name, g_test.current_failures, dt);
    }
}

#define RUN_TEST(fn) test_run_one(#fn, (fn))

static inline int test_finish(const char *suite)
{
    printf("=== %s: %d/%d tests passed (%d checks) ===\n", suite, g_test.passed, g_test.total, g_test.total_checks);
    return g_test.failed_tests == 0 ? 0 : 1;
}

/* Recursively deletes a directory and all of its contents. */
static inline void test_remove_dir_recursive(const wchar_t *dir)
{
    if (!dir || !*dir) return;
    wchar_t pattern[MAX_PATH * 4];
    if (_snwprintf_s(pattern, ARRAYSIZE(pattern), _TRUNCATE, L"%ls\\*", dir) <= 0) return;
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h != INVALID_HANDLE_VALUE) {
        do {
            if (wcscmp(fd.cFileName, L".") == 0 || wcscmp(fd.cFileName, L"..") == 0) continue;
            wchar_t child[MAX_PATH * 4];
            if (_snwprintf_s(child, ARRAYSIZE(child), _TRUNCATE, L"%ls\\%ls", dir, fd.cFileName) <= 0) continue;
            if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) {
                test_remove_dir_recursive(child);
            } else {
                SetFileAttributesW(child, FILE_ATTRIBUTE_NORMAL);
                DeleteFileW(child);
            }
        } while (FindNextFileW(h, &fd));
        FindClose(h);
    }
    SetFileAttributesW(dir, FILE_ATTRIBUTE_NORMAL);
    RemoveDirectoryW(dir);
}

/* Creates a fresh, isolated temporary folder under %TEMP% (falling back to the
 * current directory if %TEMP% is unavailable in a restricted sandbox). */
static inline bool test_make_temp_dir(const wchar_t *prefix, wchar_t *out, size_t cap)
{
    wchar_t base[MAX_PATH];
    DWORD n = GetTempPathW(ARRAYSIZE(base), base);
    if (n > 0 && n < ARRAYSIZE(base)) {
        if (_snwprintf_s(out, cap, _TRUNCATE, L"%lsyagp-%ls-%lu", base, prefix, (unsigned long)GetCurrentProcessId()) >
            0) {
            test_remove_dir_recursive(out);
            if (CreateDirectoryW(out, NULL)) return true;
        }
    }
    if (_snwprintf_s(out, cap, _TRUNCATE, L"yagp-%ls-%lu", prefix, (unsigned long)GetCurrentProcessId()) > 0) {
        test_remove_dir_recursive(out);
        if (CreateDirectoryW(out, NULL)) return true;
    }
    return false;
}

static inline void test_join_path(wchar_t *out, size_t cap, const wchar_t *dir, const wchar_t *name)
{
    _snwprintf_s(out, cap, _TRUNCATE, L"%ls\\%ls", dir, name);
}

static inline bool test_write_file(const wchar_t *path, const char *data, size_t len)
{
    FILE *f = NULL;
    if (_wfopen_s(&f, path, L"wb") != 0 || !f) return false;
    bool ok = len == 0 || fwrite(data, 1, len, f) == len;
    fclose(f);
    return ok;
}

static inline bool test_write_text(const wchar_t *path, const char *text)
{
    return test_write_file(path, text, strlen(text));
}

static inline char *test_read_file(const wchar_t *path, size_t *out_len)
{
    FILE *f = NULL;
    if (_wfopen_s(&f, path, L"rb") != 0 || !f) return NULL;
    _fseeki64(f, 0, SEEK_END);
    long long sz = _ftelli64(f);
    _fseeki64(f, 0, SEEK_SET);
    char *buf = sz >= 0 ? (char *)malloc((size_t)sz + 1) : NULL;
    if (buf) {
        size_t got = sz > 0 ? fread(buf, 1, (size_t)sz, f) : 0;
        buf[got] = 0;
        if (out_len) *out_len = got;
    }
    fclose(f);
    return buf;
}

#endif
