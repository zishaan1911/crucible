// EXPECT_EXIT: 41
// EXPECT_STDOUT_LINE: int:10
// EXPECT_STDOUT_LINE: dbl:3.5
// EXPECT_STDOUT_LINE: two:7
#include <cstdio>

int pick(int x) {
    printf("int:%d\n", x);
    return x;
}

int pick(double x) {
    printf("dbl:%.1f\n", x);
    return static_cast<int>(x * 2.0);
}

int pick(int a, int b) {
    printf("two:%d\n", a + b);
    return a + b;
}

int main() {
    short s = 10;
    int r1 = pick(s);      // promotion short -> int beats conversion short -> double
    int r2 = pick(3.5);    // exact double
    int r3 = pick(3, 4);   // 2-arg overload
    return r1 + r2 + r3 + 17; // 10 + 7 + 7 + 17 = 41
}
