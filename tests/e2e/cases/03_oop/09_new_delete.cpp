// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: +10
// EXPECT_STDOUT_LINE: -10
// EXPECT_STDOUT_LINE: ctor 1
// EXPECT_STDOUT_LINE: ctor 2
// EXPECT_STDOUT_LINE: ctor 3
// EXPECT_STDOUT_LINE: dtor 3
// EXPECT_STDOUT_LINE: dtor 2
// EXPECT_STDOUT_LINE: dtor 1
#include <cstdio>

class Item {
    int val;
public:
    Item(int v) : val(v) { printf("+%d\n", val); }
    ~Item() { printf("-%d\n", val); }
    int get() const { return val; }
};

int next_id = 1;

class Tracked {
    int id;
public:
    Tracked() {
        id = next_id++;
        printf("ctor %d\n", id);
    }
    ~Tracked() {
        printf("dtor %d\n", id);
    }
    int get_id() const { return id; }
};

int main() {
    int* p = new int(42);
    int* z = new int();
    if (*p != 42 || *z != 0) return 1;
    delete p;
    delete z;

    int* nilp = nullptr;
    delete nilp;
    delete[] nilp;

    Item* it = new Item(10);
    if (it->get() != 10) return 2;
    delete it;

    int n = 4;
    int* arr = new int[n];
    for (int i = 0; i < n; ++i) arr[i] = i * 10;
    if (arr[3] != 30) return 3;
    delete[] arr;

    Tracked* tarr = new Tracked[3];
    if (tarr[0].get_id() != 1 || tarr[2].get_id() != 3) return 4;
    delete[] tarr;

    return 0;
}
