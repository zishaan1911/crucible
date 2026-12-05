// EXPECT_COMPILE_ERROR
template <typename T>
T pick(T a, T b) {
    return a > b ? a : b;
}

int main() {
    return (int)pick(1, 2.5);
}
