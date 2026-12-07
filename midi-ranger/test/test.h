/* test.h - A deliberately tiny unit-test harness (no dependencies). */
#ifndef MR_TEST_H
#define MR_TEST_H

#include <stdio.h>

extern int g_test_failures;
extern int g_test_checks;

#define CHECK(cond)                                                              \
    do {                                                                         \
        g_test_checks++;                                                         \
        if (!(cond)) {                                                           \
            g_test_failures++;                                                   \
            fprintf(stderr, "  FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);    \
        }                                                                        \
    } while (0)

#define CHECK_EQ(a, b)                                                           \
    do {                                                                         \
        long _a = (long)(a), _b = (long)(b);                                     \
        g_test_checks++;                                                         \
        if (_a != _b) {                                                          \
            g_test_failures++;                                                   \
            fprintf(stderr, "  FAIL %s:%d: %s == %s (%ld != %ld)\n", __FILE__,   \
                    __LINE__, #a, #b, _a, _b);                                   \
        }                                                                        \
    } while (0)

#define RUN_TEST(fn)                                                             \
    do {                                                                         \
        int _before = g_test_failures;                                           \
        fn();                                                                    \
        printf("%s %s\n", g_test_failures == _before ? "  ok  " : "  FAIL", #fn); \
    } while (0)

#endif /* MR_TEST_H */
