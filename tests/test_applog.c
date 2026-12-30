/* Regression tests for applog.c: file output, escaping, session cap,
 * date rollover, concurrency, console mirroring, error paths, and re-init. */
#include "applog.h"
#include "log.h"
#include "test_framework.h"

#include <time.h>

static wchar_t s_dir[MAX_PATH * 2];
static int s_stops;

static void stop_cb(void *ctx)
{
    (void)ctx;
    ++s_stops;
}

static void clear_logs_dir(void)
{
    wchar_t pattern[MAX_PATH * 2];
    _snwprintf_s(pattern, ARRAYSIZE(pattern), _TRUNCATE, L"%ls\\*", s_dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        wchar_t file[MAX_PATH * 2];
        test_join_path(file, ARRAYSIZE(file), s_dir, fd.cFileName);
        DeleteFileW(file);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
}

static int collect_logs(wchar_t out[][MAX_PATH * 2], int cap)
{
    wchar_t pattern[MAX_PATH * 2];
    _snwprintf_s(pattern, ARRAYSIZE(pattern), _TRUNCATE, L"%ls\\yagp-*.log", s_dir);
    WIN32_FIND_DATAW fd;
    HANDLE h = FindFirstFileW(pattern, &fd);
    if (h == INVALID_HANDLE_VALUE) return 0;
    int n = 0;
    do {
        if (n < cap) test_join_path(out[n++], MAX_PATH * 2, s_dir, fd.cFileName);
    } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

static time_t make_time(int year, int mon, int day)
{
    struct tm tm;
    memset(&tm, 0, sizeof(tm));
    tm.tm_year = year - 1900;
    tm.tm_mon = mon - 1;
    tm.tm_mday = day;
    tm.tm_hour = 12;
    return mktime(&tm);
}

static void expected_log_path(wchar_t *out, size_t cap, time_t t)
{
    struct tm tm;
    localtime_s(&tm, &t);
    _snwprintf_s(out, cap, _TRUNCATE, L"%ls\\yagp-%04d%02d%02d.log", s_dir, tm.tm_year + 1900, tm.tm_mon + 1,
                 tm.tm_mday);
}

static int count_lines(const char *text)
{
    int n = 0;
    for (const char *p = text; *p; ++p) {
        if (*p == '\n') ++n;
    }
    return n;
}

static size_t max_line_length(const char *text)
{
    size_t best = 0, cur = 0;
    for (const char *p = text;; ++p) {
        if (*p == '\n' || *p == 0) {
            if (cur > best) best = cur;
            cur = 0;
            if (*p == 0) break;
        } else {
            ++cur;
        }
    }
    return best;
}

static bool long_line_has_marker(const char *text)
{
    const char *p = text;
    while (*p) {
        const char *nl = strchr(p, '\n');
        size_t n = nl ? (size_t)(nl - p) : strlen(p);
        if (n > 3000) return n >= 3 && strncmp(p + n - 3, "...", 3) == 0;
        if (!nl) break;
        p = nl + 1;
    }
    return false;
}

static void test_before_enable_and_errors(void)
{
    clear_logs_dir();
    log_info("before enable");
    wchar_t files[8][MAX_PATH * 2];
    CHECK(collect_logs(files, 8) == 0, "no log file while off");
    CHECK(applog_path()[0] == 0, "applog_path empty while off");

    DWORD err = 0;
    CHECK(!applog_start(NULL, &err) && err == ERROR_INVALID_PARAMETER, "NULL dir rejected");
    CHECK(!applog_start(L"", &err) && err == ERROR_INVALID_PARAMETER, "empty dir rejected");
    wchar_t missing[MAX_PATH * 2];
    test_join_path(missing, ARRAYSIZE(missing), s_dir, L"does-not-exist");
    CHECK(!applog_start(missing, &err) && err != 0, "nonexistent dir rejected");

    wchar_t regular[MAX_PATH * 2];
    test_join_path(regular, ARRAYSIZE(regular), s_dir, L"not-a-dir.txt");
    test_write_text(regular, "hi");
    CHECK(!applog_start(regular, &err) && err == ERROR_DIRECTORY, "file-not-dir rejected");

    /* applog_u8 edge cases. */
    char small[4];
    CHECK_STR_EQ(applog_u8(NULL, small, sizeof(small)), "", "applog_u8 NULL");
    CHECK_STR_EQ(applog_u8(L"", small, sizeof(small)), "", "applog_u8 empty");
    CHECK_STR_EQ(applog_u8(L"hi", small, sizeof(small)), "hi", "applog_u8 ascii");
    CHECK_STR_EQ(applog_u8(L"abcdef", small, sizeof(small)), "abc", "applog_u8 truncation fallback");
}

static void test_basic_file_and_append(void)
{
    clear_logs_dir();
    time_t t0 = make_time(2026, 10, 19);
    applog_test_set_time(t0);
    DWORD err = 0;
    CHECK(applog_start(s_dir, &err), "start failed (error %lu)", (unsigned long)err);
    CHECK(applog_state() == APPLOG_ON, "state ON");
    CHECK(_wcsicmp(applog_last_dir(), s_dir) == 0, "applog_last_dir recorded");
    wchar_t want[MAX_PATH * 2];
    expected_log_path(want, ARRAYSIZE(want), t0);
    CHECK(_wcsicmp(applog_path(), want) == 0, "expected path");

    log_info("first line");
    log_warn("second line");
    log_error("third line");
    log_info("multi\r\nline");
    char *longmsg = (char *)malloc(5000);
    if (longmsg) {
        memset(longmsg, 'x', 4999);
        longmsg[4999] = 0;
        log_info("%s", longmsg);
        free(longmsg);
    }

    applog_stop();
    CHECK(applog_state() == APPLOG_OFF && applog_path()[0] == 0, "stopped cleanly");

    size_t len1 = 0;
    char *text = test_read_file(want, &len1);
    CHECK(text != NULL, "log file readable");
    if (text) {
        CHECK(strstr(text, "logging enabled:") != NULL, "enabled line");
        CHECK(strstr(text, "first line") && strstr(text, "second line") && strstr(text, "third line"),
              "logged lines present");
        CHECK(strstr(text, "WARN  test_applog.c") != NULL, "level and source");
        CHECK(strstr(text, "multi\\r\\nline") != NULL && strstr(text, "multi\r\nline") == NULL, "CR/LF escaped");
        CHECK(strstr(text, "logging stopped") != NULL, "stopped line");
        CHECK(count_lines(text) == 7, "line count %d", count_lines(text));
        CHECK(max_line_length(text) <= 4095, "max line bounded");
        CHECK(long_line_has_marker(text), "long line has ellipsis");
        free(text);
    }

    /* Same-day restart appends instead of overwriting. */
    CHECK(applog_start(s_dir, &err), "second start");
    log_info("appended line");
    applog_stop();
    size_t len2 = 0;
    text = test_read_file(want, &len2);
    CHECK(text != NULL && len2 > len1 && strstr(text, "first line") && strstr(text, "appended line"),
          "appended on same day");
    free(text);

    /* Writes while off do not touch the file. */
    log_info("while off");
    size_t len3 = 0;
    text = test_read_file(want, &len3);
    CHECK(text != NULL && len3 == len2, "no writes while off");
    free(text);
}

static void test_session_cap(void)
{
    clear_logs_dir();
    applog_test_set_time(make_time(2026, 10, 20));
    s_stops = 0;
    DWORD err = 0;
    CHECK(applog_start(s_dir, &err), "cap start");

    char line[160];
    memset(line, 'y', sizeof(line) - 1);
    line[sizeof(line) - 1] = 0;
    for (int i = 0; i < 200 && applog_state() == APPLOG_ON; ++i)
        log_info("%s", line);

    CHECK(applog_state() == APPLOG_OFF, "cap stopped logging");
    CHECK(s_stops == 1, "stop callback invoked once");

    wchar_t files[8][MAX_PATH * 2];
    CHECK(collect_logs(files, 8) == 1, "one capped file");
    size_t len = 0;
    char *text = test_read_file(files[0], &len);
    CHECK(text != NULL && len <= 8192 + 256, "size bounded (%zu)", len);
    if (text) {
        CHECK(strstr(text, "8 KiB session limit reached") != NULL, "KiB limit message");
        free(text);
    }

    log_info("after cap");
    size_t after = 0;
    text = test_read_file(files[0], &after);
    CHECK(text != NULL && after == len, "no writes after cap");
    free(text);
}

static void test_date_rollover(void)
{
    clear_logs_dir();
    time_t d1 = make_time(2026, 11, 1);
    time_t d2 = make_time(2026, 11, 2);
    applog_test_set_time(d1);
    DWORD err = 0;
    CHECK(applog_start(s_dir, &err), "rollover start");
    log_info("day one");
    applog_test_set_time(d2);
    log_info("day two");
    applog_stop();

    wchar_t p1[MAX_PATH * 2], p2[MAX_PATH * 2];
    expected_log_path(p1, ARRAYSIZE(p1), d1);
    expected_log_path(p2, ARRAYSIZE(p2), d2);
    char *t1 = test_read_file(p1, NULL);
    char *t2 = test_read_file(p2, NULL);
    CHECK(t1 && strstr(t1, "day one") && !strstr(t1, "day two"), "day 1 file content");
    CHECK(t2 && strstr(t2, "day two"), "day 2 file content");
    free(t1);
    free(t2);
}

static DWORD WINAPI log_worker(void *param)
{
    int id = (int)(intptr_t)param;
    for (int i = 0; i < 20; ++i)
        log_info("thread %d line %d", id, i);
    return 0;
}

static void test_threads(void)
{
    clear_logs_dir();
    applog_test_set_time(make_time(2026, 12, 3));
    DWORD err = 0;
    CHECK(applog_start(s_dir, &err), "thread start");

    enum { THREADS = 4 };
    HANDLE threads[THREADS];
    for (int i = 0; i < THREADS; ++i) {
        threads[i] = CreateThread(NULL, 0, log_worker, (void *)(intptr_t)i, 0, NULL);
        CHECK(threads[i] != NULL, "spawn thread %d", i);
    }
    for (int i = 0; i < THREADS; ++i) {
        if (threads[i]) {
            WaitForSingleObject(threads[i], 5000);
            CloseHandle(threads[i]);
        }
    }
    applog_stop();

    wchar_t files[8][MAX_PATH * 2];
    CHECK(collect_logs(files, 8) == 1, "one thread log file");
    char *text = test_read_file(files[0], NULL);
    CHECK(text != NULL && count_lines(text) == THREADS * 20 + 2, "all thread lines written");
    if (text) {
        for (int id = 0; id < THREADS; ++id) {
            for (int i = 0; i < 20; ++i) {
                char needle[64];
                _snprintf_s(needle, sizeof(needle), _TRUNCATE, "thread %d line %d", id, i);
                CHECK(strstr(text, needle) != NULL, "missing %s", needle);
            }
        }
        free(text);
    }
}

static void test_console_output(void)
{
    clear_logs_dir();
    wchar_t out_path[MAX_PATH * 2], err_path[MAX_PATH * 2];
    test_join_path(out_path, ARRAYSIZE(out_path), s_dir, L"console-out.txt");
    test_join_path(err_path, ARRAYSIZE(err_path), s_dir, L"console-err.txt");
    HANDLE out =
        CreateFileW(out_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    HANDLE err =
        CreateFileW(err_path, GENERIC_WRITE, FILE_SHARE_READ, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
    CHECK(out != INVALID_HANDLE_VALUE && err != INVALID_HANDLE_VALUE, "create redirected streams");
    if (out == INVALID_HANDLE_VALUE || err == INVALID_HANDLE_VALUE) {
        if (out != INVALID_HANDLE_VALUE) CloseHandle(out);
        if (err != INVALID_HANDLE_VALUE) CloseHandle(err);
        return;
    }

    HANDLE saved_out = GetStdHandle(STD_OUTPUT_HANDLE);
    HANDLE saved_err = GetStdHandle(STD_ERROR_HANDLE);
    SetStdHandle(STD_OUTPUT_HANDLE, out);
    SetStdHandle(STD_ERROR_HANDLE, err);
    CHECK(applog_attach_console(), "attach console to redirected handles");
    log_info("console info line");
    log_warn("console warn line");
    log_error("console error line");
    applog_detach_console();
    log_info("after detach line");

    SetStdHandle(STD_OUTPUT_HANDLE, saved_out);
    SetStdHandle(STD_ERROR_HANDLE, saved_err);
    CloseHandle(out);
    CloseHandle(err);

    char *out_text = test_read_file(out_path, NULL);
    char *err_text = test_read_file(err_path, NULL);
    CHECK(out_text && strstr(out_text, "console info line") && !strstr(out_text, "console warn line") &&
              !strstr(out_text, "after detach line"),
          "stdout routing");
    CHECK(err_text && strstr(err_text, "console warn line") && strstr(err_text, "console error line") &&
              !strstr(err_text, "console info line"),
          "stderr routing");
    free(out_text);
    free(err_text);
}

static void test_reinit_idempotent(void)
{
    /* Regression: shutdown followed by init must not duplicate callbacks. */
    clear_logs_dir();
    applog_shutdown();
    applog_init();
    applog_set_stop_callback(stop_cb, NULL);
    applog_test_set_time(make_time(2026, 12, 10));
    DWORD err = 0;
    CHECK(applog_start(s_dir, &err), "start after re-init");
    log_info("single delivery");
    applog_stop();

    wchar_t files[8][MAX_PATH * 2];
    CHECK(collect_logs(files, 8) == 1, "one file after re-init");
    char *text = test_read_file(files[0], NULL);
    CHECK(text != NULL && count_lines(text) == 3, "no duplicate sink lines (%d)", text ? count_lines(text) : -1);
    free(text);
}

int main(void)
{
    CHECK(test_make_temp_dir(L"applog", s_dir, ARRAYSIZE(s_dir)), "create temp dir");
    applog_init();
    applog_set_stop_callback(stop_cb, NULL);

    RUN_TEST(test_before_enable_and_errors);
    RUN_TEST(test_basic_file_and_append);
    RUN_TEST(test_session_cap);
    RUN_TEST(test_date_rollover);
    RUN_TEST(test_threads);
    RUN_TEST(test_console_output);
    RUN_TEST(test_reinit_idempotent);

    applog_shutdown();
    test_remove_dir_recursive(s_dir);
    return test_finish("test_applog");
}
