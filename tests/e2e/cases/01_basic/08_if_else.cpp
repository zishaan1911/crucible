// EXPECT_EXIT: 14
int classify(int x) {
    if (x < 0)
        return 1;
    else if (x == 0)
        return 2;
    else
        return 3;
}

int dangling_else(int a, int b) {
    int res = 0;
    if (a > 0)
        if (b > 0)
            res = 10;
        else
            res = 20; // must bind to inner if (b > 0)
    return res;
}

int main() {
    // classify(-5)=1, classify(0)=2, classify(9)=3 => 6
    // dangling_else(1, 0) = 20, dangling_else(0, 1) = 0
    return classify(-5) + classify(0) + classify(9) + dangling_else(1, 0) + dangling_else(0, 1) - 12; // 14
}
