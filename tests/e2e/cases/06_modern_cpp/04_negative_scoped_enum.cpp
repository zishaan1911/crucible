// EXPECT_COMPILE_ERROR
enum class Color {
    Red = 1,
    Blue = 2,
};

int main() {
    int x = Color::Red;
    return x;
}
