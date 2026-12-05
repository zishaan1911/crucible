// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: 10
// EXPECT_STDOUT_LINE: 25
// EXPECT_STDOUT_LINE: 42
extern "C" {
    void __cppc_print_int(int x);
}

void print_sum(int a, int b) {
    __cppc_print_int(a + b);
}

void log_early(int x) {
    if (x < 0) return;
    __cppc_print_int(x);
}

int main() {
    print_sum(4, 6);
    log_early(-5);
    log_early(25);
    __cppc_print_int(42);
    return 0;
}
