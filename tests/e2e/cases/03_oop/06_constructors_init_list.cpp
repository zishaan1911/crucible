// EXPECT_EXIT: 42
class Counter {
    int value;
    int step;
public:
    Counter() : value(0), step(1) {}
    Counter(int v, int s = 2) : value(v), step(s) {}

    void bump() { value += step; }
    int get() const { return value; }
};

struct Pair {
    Counter first;
    Counter second;

    Pair(int a, int b) : first(a, 3), second(b, 5) {}
};

int main() {
    Counter c1;        // 0, step 1
    Counter c2(10);    // 10, step 2
    Counter c3(5, 4);  // 5, step 4
    c1.bump();         // 1
    c2.bump();         // 12
    c3.bump();         // 9

    Pair pr(10, 4);
    pr.first.bump();   // 13
    pr.second.bump();  // 9
    // 1 + 12 + 9 + 13 + 9 = 44 - 2 = 42
    return c1.get() + c2.get() + c3.get() + pr.first.get() + pr.second.get() - 2;
}
