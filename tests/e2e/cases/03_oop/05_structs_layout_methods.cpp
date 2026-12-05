// EXPECT_EXIT: 39
struct Padded {
    char tag;
    int value;
    char flag;
    double weight;
};

struct Vec2 {
    int x;
    int y;

    int dot(const Vec2& other) const {
        return this->x * other.x + y * other.y;
    }

    Vec2 scaled(int k) const {
        Vec2 res = {x * k, y * k};
        return res;
    }
};

Vec2 add_vecs(Vec2 a, Vec2 b) {
    Vec2 r = {a.x + b.x, a.y + b.y};
    return r;
}

int main() {
    Vec2 a = {2, 3};
    Vec2 b = {4, 5};
    Vec2 c = add_vecs(a, b).scaled(1); // {6, 8}
    Vec2* p = &c;
    int d = p->dot(a); // 6*2 + 8*3 = 12 + 24 = 36
    // sizeof(Padded) = 24
    return (sizeof(Padded) == 24) ? (d + 3) : 0; // 39
}
