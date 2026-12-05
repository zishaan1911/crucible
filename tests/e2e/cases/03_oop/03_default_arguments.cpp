// EXPECT_EXIT: 49
int calc(int a, int b = 10, int c = 20);

int calc(int a, int b, int c) {
    return a + b + c;
}

int main() {
    int r1 = calc(1);       // 1 + 10 + 20 = 31
    int r2 = calc(1, 2);    // 1 + 2 + 20 = 23
    int r3 = calc(1, 2, 3); // 1 + 2 + 3 = 6
    return r1 + r2 + r3 - 11; // 60 - 11 = 49
}
