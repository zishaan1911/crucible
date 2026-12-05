// EXPECT_EXIT: 47
int classify(int k) {
    int out = 0;
    switch (k) {
        case 1:
        case 2:
            out = 10; // both 1 and 2 fall through to out = 10 + 5 = 15
        case 3:
            out += 5;
            break;
        case -1:
            out = 7;
            break;
        default:
            out = 100;
            break;
    }
    return out;
}

int main() {
    int sum = 0;
    for (int i = 0; i < 4; ++i) {
        switch (i) {
            case 0: continue; // continue must target the enclosing for loop
            case 1: sum += classify(1); break;  // 15
            case 2: sum += classify(-1); break; // 7
            default: sum += classify(99) - 75; break; // 25
        }
    }
    return sum; // 15 + 7 + 25 = 47
}
