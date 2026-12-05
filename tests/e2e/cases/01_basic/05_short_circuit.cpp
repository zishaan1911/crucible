// EXPECT_EXIT: 33
int main() {
    int x = 0;
    int side = 0;
    // Must short-circuit before 10 / x (no div-by-zero!) and before ++side
    if (x != 0 && (10 / x) > 1) {
        return 100;
    }
    if (false && (++side > 0)) {
        return 101;
    }
    if (true || (++side > 0)) {
        side += 30;
    }
    x = 2;
    if (x != 0 && (10 / x) == 5) {
        side += 3;
    }
    return side; // 33
}
