// EXPECT_EXIT: 58
int main() {
    int a = 0x0F & 0x36;   // 6
    int b = 0x0A | 0x05;   // 15
    int c = 0xFF ^ 0xF0;   // 15
    int d = (~(-5));       // 4
    int e = 3 << 3;        // 24
    int f = (-32) >> 2;    // -8
    return a + b + c + d + e + f + 2; // 6 + 15 + 15 + 4 + 24 - 8 + 2 = 58
}
