// EXPECT_EXIT: 108
// EXPECT_STDOUT_LINE: 36
// EXPECT_STDOUT_LINE: 72
extern "C" void __cppc_print_int(int x);

int sum6(int a, int b, int c, int d, int e, int f) {
    return a + b + c + d + e + f;
}

int sum8(int a, int b, int c, int d, int e, int f, int g, int h) {
    int part = sum6(a, b, c, d, e, f);
    __cppc_print_int(a + b + c + d + e + f + g + h);
    return part + g + h;
}

int main() {
    int x = sum8(1, 2, 3, 4, 5, 6, 7, 8);    // 36
    int y = sum8(2, 4, 6, 8, 10, 12, 14, 16); // 72
    return x + y; // 108
}
