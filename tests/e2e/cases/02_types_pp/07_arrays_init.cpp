// EXPECT_EXIT: 38
int dot(int a[], int b[], int n) {
    int s = 0;
    for (int i = 0; i < n; ++i) {
        s += a[i] * b[i];
    }
    return s;
}

int main() {
    int a[] = {1, 2, 3, 4};
    int b[4] = {5, 6}; // {5, 6, 0, 0}
    // dot = 1*5 + 2*6 + 0 + 0 = 17
    double d[3] = {1.5, 2.5, 3.0};
    double dsum = d[0] + d[1] + d[2]; // 7.0
    char letters[4] = {'a', 'b', 'c', 'd'};
    int csum = (letters[3] - letters[0]); // 3
    return dot(a, b, 4) + (int)dsum + csum + 11; // 17 + 7 + 3 + 11 = 38
}
