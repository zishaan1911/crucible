// EXPECT_EXIT: 51
int main() {
    int x = 10;
    int a = ++x; // x=11, a=11
    int b = x++; // x=12, b=11
    int c = --x; // x=11, c=11
    int d = x--; // x=10, d=11
    {
        int x = 3;
        x *= 2;
        d += x; // d = 17
    }
    x -= 3; // x = 7
    // a=11, b=11, c=11, d=17, x=7 -> sum = 57 - 6 = 51
    return a + b + c + d + x - 6;
}
