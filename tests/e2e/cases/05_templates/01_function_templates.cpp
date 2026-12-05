// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: 7
// EXPECT_STDOUT_LINE: 4.5
// EXPECT_STDOUT_LINE: 15
// EXPECT_STDOUT_LINE: 99
// EXPECT_STDOUT_LINE: 11
// EXPECT_STDOUT_LINE: 17
#include <iostream>

template <typename T>
T my_max(T a, T b) {
    return a > b ? a : b;
}

template <typename A, typename B>
double mix_add(A a, B b) {
    return a + b;
}

int pick_val(int x) {
    return 99;
}

template <typename T>
int pick_val(T x) {
    return 11;
}

template <typename T>
T add_one(T x) {
    return x + 1;
}

template <typename T>
T square_plus_one(T x) {
    return add_one(x * x);
}

int main() {
    std::cout << my_max(3, 7) << "\n";
    std::cout << my_max<double>(4, 4.5) << "\n";
    std::cout << mix_add(10, 5.0) << "\n";
    std::cout << pick_val(42) << "\n";
    std::cout << pick_val(3.5) << "\n";
    std::cout << square_plus_one(4) << "\n";
    return 0;
}
