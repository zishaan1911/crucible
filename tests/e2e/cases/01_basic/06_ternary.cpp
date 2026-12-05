// EXPECT_EXIT: 25
int main() {
    int a = 10, b = 20;
    int mx = (a > b) ? a : b;
    int nested = (a == 10) ? ((b == 20) ? 5 : 99) : 88;
    return mx + nested; // 25
}
