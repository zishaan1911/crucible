// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: +1
// EXPECT_STDOUT_LINE: +2
// EXPECT_STDOUT_LINE: -2
// EXPECT_STDOUT_LINE: -1
// EXPECT_STDOUT_LINE: +10
// EXPECT_STDOUT_LINE: +20
// EXPECT_STDOUT_LINE: -20
// EXPECT_STDOUT_LINE: -10
// EXPECT_STDOUT_LINE: +99
// EXPECT_STDOUT_LINE: -99
#include <cstdio>

class Guard {
    int id;
public:
    Guard(int i) : id(i) { printf("+%d\n", id); }
    ~Guard() { printf("-%d\n", id); }
    int get() const { return id; }
};

int early_ret(int x) {
    Guard g(99);
    return g.get() + x; // must read g.get() BEFORE ~Guard() runs
}

int main() {
    {
        Guard g1(1);
        Guard g2(2);
    }

    for (int i = 0; i < 3; ++i) {
        Guard outer(10);
        if (i == 0) {
            Guard inner(20);
            break; // must destroy inner(20) then outer(10)
        }
    }

    int v = early_ret(1);
    return (v == 100) ? 0 : 1;
}
