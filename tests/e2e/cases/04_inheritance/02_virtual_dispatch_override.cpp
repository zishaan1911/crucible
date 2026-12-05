// EXPECT_EXIT: 0

struct Shape {
    virtual int area() const = 0;
    virtual int kind() const { return 0; }
    int doubled_area() const { return area() * 2; }
};

struct Rect : public Shape {
    int w;
    int h;
    Rect(int pw, int ph) : w(pw), h(ph) {}
    int area() const override { return w * h; }
    int kind() const override { return 10; }
};

struct Square : public Rect {
    Square(int side) : Rect(side, side) {}
    int kind() const override { return Rect::kind() + 1; }
};

struct Concrete : public Shape {
    int area() const override { return 42; }
};

int eval_area(const Shape& s) {
    return s.area();
}

int main() {
    Rect r(3, 5);
    Square sq(4);
    Concrete c;

    Shape* p1 = &r;
    Shape* p2 = &sq;
    Shape* p3 = &c;

    if (p1->area() != 15 || p1->kind() != 10) return 1;
    if (p2->area() != 16 || p2->kind() != 11) return 2;
    if (p3->area() != 42 || p3->kind() != 0) return 3;

    if (eval_area(r) != 15 || eval_area(sq) != 16) return 4;
    if (p1->doubled_area() != 30 || p2->doubled_area() != 32 || p3->doubled_area() != 84) return 5;

    return 0;
}
