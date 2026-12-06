// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: folded: 42
// EXPECT_STDOUT_LINE: pressure_int: 118
// EXPECT_STDOUT_LINE: pressure_fp: 45
// EXPECT_STDOUT_LINE: fib12: 144
#include <iostream>

int bump(int x) {
    return x + 1;
}

int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

int int_pressure(int base) {
    int a = base + 1;
    int b = base + 2;
    int c = base + 3;
    int d = base + 4;
    int e = base + 5;
    int f = base + 6;
    int g = base + 7;
    int h = base + 8;
    int i = base + 9;
    int j = base + 10;
    int k = base + 11;
    int l = base + 12;

    int mid = bump(base);
    int total = 0;
    for (int iter = 0; iter < 3; ++iter) {
        total += (a + b + c + d) - (a + b + c + d);
        if (iter == 2) {
            total += a + b + c + d + e + f + g + h + i + j + k + l + mid;
        }
    }
    return total;
}

double fp_pressure(double x) {
    double d1 = x + 1.0;
    double d2 = x + 2.0;
    double d3 = x + 3.0;
    double d4 = x + 4.0;
    double d5 = x + 5.0;
    double d6 = x + 6.0;
    double d7 = x + 7.0;
    double d8 = x + 8.0;
    double d9 = x + 9.0;
    int ignored = bump(0);
    (void)ignored;
    return d1 + d2 + d3 + d4 + d5 + d6 + d7 + d8 + d9;
}

int main() {
    int cfold = (2 + 3 * 4) * 3;  // 42
    if (false) {
        cfold = -999;
    }
    if (1 == 1) {
        cfold = cfold + 0;
    }
    std::cout << "folded: " << cfold << "\n";
    std::cout << "pressure_int: " << int_pressure(3) << "\n";
    std::cout << "pressure_fp: " << fp_pressure(0.0) << "\n";
    std::cout << "fib12: " << fib(12) << "\n";
    return 0;
}
