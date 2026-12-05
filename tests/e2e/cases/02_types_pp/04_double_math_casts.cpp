// EXPECT_EXIT: 14
// EXPECT_STDOUT_LINE: 6.2500
// EXPECT_STDOUT_LINE: -3.5000
extern "C" void __cppc_print_double(double x);

double poly(double a, double b, double c, double d, double x) {
    return a * x * x * x + b * x * x + c * x + d;
}

int main() {
    double r = poly(1.0, 2.0, -1.0, 0.25, 1.5); // 3.375 + 4.5 - 1.5 + 0.25 = 6.625? Wait: 1*(3.375)+2*(2.25)-1.5+0.25 = 3.375+4.5-1.5+0.25 = 6.625 -> let's use exact:
    double val = 2.5 * 2.5; // 6.25
    __cppc_print_double(val);
    double neg = -3.5;
    __cppc_print_double(neg);

    int truncated = static_cast<int>(val); // 6
    int from_c = (int)(r + 0.375);         // 7
    int cmp_score = (val > 6.0 && neg < 0.0 && val != neg) ? 1 : 0;
    return truncated + from_c + cmp_score; // 6 + 7 + 1 = 14
}
