// EXPECT_EXIT: 31
// EXPECT_STDOUT_LINE: 6
// EXPECT_STDOUT_LINE: 25
extern "C" void __cppc_print_int(int x);

int gcd(int a, int b) {
    while (b != 0) {
        int t = a % b;
        a = b;
        b = t;
    }
    return a;
}

bool is_prime(int n) {
    if (n < 2) return false;
    for (int d = 2; d * d <= n; ++d) {
        if (n % d == 0) return false;
    }
    return true;
}

int main() {
    int g = gcd(54, 24); // 6
    int primes = 0;
    for (int n = 2; n <= 100; ++n) {
        if (is_prime(n)) ++primes;
    }
    // 25 primes <= 100
    __cppc_print_int(g);
    __cppc_print_int(primes);
    return g + primes; // 31
}
