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
