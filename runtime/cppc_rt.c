#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

void* __cppc_new(size_t sz) {
    return malloc(sz ? sz : 1);
}

void __cppc_delete(void* p) {
    free(p);
}

void __cppc_print_int(int x) {
    printf("%d\n", x);
    fflush(stdout);
}

void __cppc_print_double(double x) {
    printf("%.4f\n", x);
    fflush(stdout);
}

void __cppc_print_i64(long long x) {
    printf("%lld\n", x);
    fflush(stdout);
}
