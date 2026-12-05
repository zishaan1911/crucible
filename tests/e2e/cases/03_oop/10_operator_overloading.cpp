// EXPECT_EXIT: 0

struct Vec2 {
    int x;
    int y;

    Vec2(int vx = 0, int vy = 0) : x(vx), y(vy) {}

    Vec2 operator+(const Vec2& o) const {
        return Vec2(x + o.x, y + o.y);
    }

    Vec2 operator-(const Vec2& o) const {
        return Vec2(x - o.x, y - o.y);
    }

    Vec2& operator+=(const Vec2& o) {
        x += o.x;
        y += o.y;
        return *this;
    }

    Vec2& operator=(const Vec2& o) {
        x = o.x;
        y = o.y;
        return *this;
    }

    bool operator==(const Vec2& o) const {
        return x == o.x && y == o.y;
    }

    bool operator!=(const Vec2& o) const {
        return !(*this == o);
    }
};

Vec2 operator*(const Vec2& v, int s) {
    return Vec2(v.x * s, v.y * s);
}

Vec2 operator*(int s, const Vec2& v) {
    return Vec2(v.x * s, v.y * s);
}

class IntBuf {
    int data[4];
public:
    IntBuf() {
        for (int i = 0; i < 4; ++i) data[i] = 0;
    }

    int& operator[](int idx) {
        return data[idx];
    }

    int operator[](int idx) const {
        return data[idx];
    }
};

struct Adder {
    int base;

    Adder(int b) : base(b) {}

    int operator()(int x) const {
        return base + x;
    }

    int operator()(int x, int y) const {
        return base + x + y;
    }
};

int main() {
    Vec2 a(1, 2);
    Vec2 b(3, 4);
    Vec2 c = a + b;
    if (c != Vec2(4, 6)) return 1;

    Vec2 d = b - a;
    if (!(d == Vec2(2, 2))) return 2;

    c += Vec2(1, -1);
    if (c.x != 5 || c.y != 5) return 3;

    Vec2 e;
    e = c;
    if (e != Vec2(5, 5)) return 4;

    Vec2 f = 2 * a;
    Vec2 g = b * 3;
    if (f.x != 2 || f.y != 4 || g.x != 9 || g.y != 12) return 5;

    IntBuf buf;
    buf[0] = 11;
    buf[2] = 33;
    int first = buf[0];
    const IntBuf& cbuf = buf;
    if (first != 11 || cbuf[2] != 33) return 6;

    Adder add(100);
    if (add(7) != 107) return 7;
    if (add(10, 20) != 130) return 8;

    return 0;
}
