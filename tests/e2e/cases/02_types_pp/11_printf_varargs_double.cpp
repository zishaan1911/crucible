// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: int=42 dbl=3.25 str=ok
// EXPECT_STDOUT_LINE: a=1 b=2.5 c=3 d=4.5 e=5
#include <cstdio>

int main() {
    double x = 3.25;
    printf("int=%d dbl=%.2f str=%s\n", 42, x, "ok");
    printf("a=%d b=%.1f c=%d d=%.1f e=%d\n", 1, 2.5, 3, 4.5, 5);
    return 0;
}
