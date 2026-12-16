// Minimal test harness: CHECK keeps going, main returns the failure count.
#ifndef CHECK_H
#define CHECK_H
#include <stdio.h>
static int check_failures;
#define CHECK(cond) do { if (!(cond)) { check_failures++; \
    fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); } } while (0)
#define CHECK_EQ(a, b) do { long long _a = (long long)(a), _b = (long long)(b); if (_a != _b) { check_failures++; \
    fprintf(stderr, "%s:%d: %s == %s failed (%lld vs %lld)\n", __FILE__, __LINE__, #a, #b, _a, _b); } } while (0)
#define CHECK_DONE() do { \
        if (check_failures) fprintf(stderr, "%d failure(s)\n", check_failures); \
        else printf("ok\n"); \
        return check_failures ? 1 : 0; \
    } while (0)
#endif
