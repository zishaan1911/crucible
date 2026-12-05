// EXPECT_EXIT: 37
int val = 5;

namespace math::inner {
    int val = 10;

    int compute(int x) {
        return x + val + ::val; // x + 10 + 5
    }
}

namespace math {
    int bonus = 2;
}

namespace math {
    // Reopened namespace sees earlier declarations in math
    int get_bonus() {
        return bonus;
    }
}

int main() {
    int a = math::inner::compute(10); // 25
    using namespace math;
    int b = get_bonus();              // 2
    int c = ::val + inner::val - 5;   // 5 + 10 - 5 = 10
    return a + b + c;                 // 37
}
