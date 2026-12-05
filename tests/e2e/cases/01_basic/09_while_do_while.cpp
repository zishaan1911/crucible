// EXPECT_EXIT: 37
int main() {
    int sum = 0;
    int i = 0;
    while (i < 10) {
        ++i;
        if (i % 2 == 0) continue;
        if (i > 7) break;
        sum += i; // 1 + 3 + 5 + 7 = 16
    }

    int d = 0;
    do {
        d += 7;
    } while (d < 20); // 7 -> 14 -> 21

    return sum + d; // 16 + 21 = 37
}
