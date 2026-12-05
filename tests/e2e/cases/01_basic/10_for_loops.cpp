// EXPECT_EXIT: 36
int main() {
    int total = 0;
    for (int i = 1; i <= 4; ++i) {
        for (int j = 1; j <= 4; ++j) {
            if (j == 2) continue;
            if (j == 4) break;
            total += i + j; // j in {1, 3} => (i+1)+(i+3) = 2i+4
        }
    }
    // sum_{i=1..4} (2i + 4) = 6 + 8 + 10 + 12 = 36
    return total;
}
