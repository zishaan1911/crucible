// EXPECT_EXIT: 55
int sum_range(const int* begin, const int* end) {
    int s = 0;
    for (const int* p = begin; p < end; ++p) {
        s += *p;
    }
    return s;
}

int main() {
    int data[5] = {10, 20, 30, 40, 50};
    int* p = data;
    int* q = p + 4;
    long long diff = q - p; // 4
    *q = 5;
    *(p + 1) += 2; // data = {10, 22, 30, 40, 5} => sum = 107

    int* nullp = nullptr;
    if (nullp != nullptr) return 999;

    int total = sum_range(data, data + 5); // 107
    // 107 - 56 + 4 = 55
    return total - 56 + (int)diff;
}
