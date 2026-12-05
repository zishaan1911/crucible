// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: auto: 42 42 3.5
// EXPECT_STDOUT_LINE: fn: 15 11
// EXPECT_STDOUT_LINE: unscoped: 10 12 3
// EXPECT_STDOUT_LINE: scoped: 200 1 0 2
#include <iostream>

enum LegacyFlag {
    FLAG_NONE = 0,
    FLAG_READ = 1,
    FLAG_WRITE = 2,
    FLAG_EXEC = 4,
};

enum class Color : int {
    Red = 10,
    Green = 20,
    Blue = 30,
};

auto add_ints(int a, int b) {
    return a + b;
}

auto pick_bigger(int a, int b) {
    if (a > b) return a;
    return b;
}

int color_score(Color c) {
    switch (c) {
        case Color::Red: return 100;
        case Color::Green: return 200;
        case Color::Blue: return 300;
        default: return -1;
    }
}

int main() {
    auto x = 40;
    const auto& rx = x;
    auto* px = &x;
    *px = 42;
    auto d = 3.5;
    std::cout << "auto: " << x << " " << rx << " " << d << "\n";
    std::cout << "fn: " << add_ints(7, 8) << " " << pick_bigger(11, 5) << "\n";

    LegacyFlag f = FLAG_WRITE;
    int mask = f + 10;
    int comb = FLAG_READ | FLAG_WRITE;
    std::cout << "unscoped: " << f + 8 << " " << mask << " " << comb << "\n";

    Color c = Color::Green;
    bool eq = (c == Color::Green);
    bool lt = (Color::Blue < Color::Red);
    std::cout << "scoped: " << color_score(c) << " " << (int)eq << " " << (int)lt << " "
              << (static_cast<int>(Color::Green) / 10) << "\n";
    return 0;
}
