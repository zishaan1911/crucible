// EXPECT_EXIT: 0

class Base {
protected:
    int x;
public:
    Base(int a) : x(a) {}
    int get_x() const { return x; }
    int mul(int k) const { return x * k; }
};

class Derived : public Base {
    int y;
public:
    Derived(int a, int b) : Base(a), y(b) {}
    int get_y() const { return y; }
    int sum() const { return x + y; }
};

int read_base_ref(const Base& b) {
    return b.get_x();
}

int main() {
    Derived d(10, 25);
    if (d.get_x() != 10 || d.get_y() != 25 || d.sum() != 35) return 1;
    if (d.mul(3) != 30) return 2;

    Base* bp = &d;
    if (bp->get_x() != 10) return 3;

    Base& br = d;
    if (br.mul(2) != 20) return 4;
    if (read_base_ref(d) != 10) return 5;

    Derived* dp = static_cast<Derived*>(bp);
    if (dp->sum() != 35) return 6;

    Derived& dr = static_cast<Derived&>(br);
    if (dr.get_y() != 25) return 7;

    return 0;
}
