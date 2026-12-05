// EXPECT_EXIT: 17
int main() {
    bool t = true;
    bool f = false;
    int score = 0;
    if (t && !f) score += 1;
    if (3 < 5 && 5 <= 5) score += 2;
    if (10 > 2 && 10 >= 10) score += 4;
    if (7 == 7 && 7 != 8) score += 8;
    if (!(3 > 5)) score += 2;
    return score; // 1 + 2 + 4 + 8 + 2 = 17
}
