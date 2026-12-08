// EXPECT_EXIT: 0

int g_init_calls = 0;

int compute_seed() {
    ++g_init_calls;
    return 100;
}

int next_const_static() {
    static int counter = 10;
    counter += 5;
    return counter;
}

int next_dynamic_static() {
    static int val = compute_seed();
    val += 1;
    return val;
}

struct Math {
    int bias;
    Math(int b) : bias(b) {}

    static int add(int a, int b) {
        return a + b;
    }

    static int seq() {
        static int s = 0;
        ++s;
        return s;
    }

    int add_with_bias(int a) const {
        return add(a, bias);
    }
};

int main() {
    if (next_const_static() != 15) return 1;
    if (next_const_static() != 20) return 2;
    if (next_const_static() != 25) return 3;

    if (g_init_calls != 0) return 4;
    if (next_dynamic_static() != 101) return 5;
    if (next_dynamic_static() != 102) return 6;
    if (next_dynamic_static() != 103) return 7;
    if (g_init_calls != 1) return 8;

    if (Math::add(7, 8) != 15) return 9;
    Math m(4);
    if (m.add(3, 5) != 8) return 10;
    if (m.add_with_bias(6) != 10) return 11;
    if (Math::seq() != 1 || m.seq() != 2 || Math::seq() != 3) return 12;

    return 0;
}
