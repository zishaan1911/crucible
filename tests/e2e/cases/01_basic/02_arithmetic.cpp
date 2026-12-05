// EXPECT_EXIT: 23
int main() {
    int a = 2 + 3 * 4;       // 14
    int b = (2 + 3) * 4;     // 20
    int c = -7 / 2;          // -3
    int d = -7 % 3;          // -1
    int e = +5 - (-8);       // 13
    return a + b + c + d + e - 20; // 14 + 20 - 3 - 1 + 13 - 20 = 23
}
