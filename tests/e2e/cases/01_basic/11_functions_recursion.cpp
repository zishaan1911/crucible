// EXPECT_EXIT: 196
int fib(int n);
bool is_odd(int n);

bool is_even(int n) {
    if (n == 0) return true;
    return is_odd(n - 1);
}

bool is_odd(int n) {
    if (n == 0) return false;
    return is_even(n - 1);
}

int fact(int n) {
    if (n <= 1) return 1;
    return n * fact(n - 1);
}

int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

int main() {
    int f10 = fib(10);     // 55
    int fac5 = fact(5);    // 120
    int ev = is_even(14) ? 10 : 0;  // 10
    int od = is_odd(15) ? 11 : 0;   // 11
    return f10 + fac5 + ev + od;    // 196
}
