// EXPECT_EXIT: 21
// EXPECT_STDOUT_LINE: 400000000000
extern "C" void __cppc_print_i64(long long x);

typedef unsigned int u32;
using u64 = unsigned long long;

int main() {
    char ch = 'A';
    unsigned char uc = 250;
    short sh = -12;
    u32 u = 4000000000u;
    long long big = 400000000000LL;
    __cppc_print_i64(big);

    int arr[4];
    u64 sizes = sizeof(char) + sizeof(short) + sizeof(int) + sizeof(long long) + sizeof(double) +
                sizeof(arr); // 1 + 2 + 4 + 8 + 8 + 16 = 39

    int ok = 0;
    if (ch == 65) ++ok;
    if (uc > 200) ++ok;
    if (sh == -12) ++ok;
    if (u > 3000000000u) ++ok;
    if ((u >> 1) == 2000000000u) ++ok;
    if (sizes == 39) ok += 16;
    return ok; // 21
}
