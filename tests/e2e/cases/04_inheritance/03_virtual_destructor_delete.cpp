// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: ~Derived 10
// EXPECT_STDOUT_LINE: ~Guard 10
// EXPECT_STDOUT_LINE: ~Base 10
// EXPECT_STDOUT_LINE: ~Derived 2
// EXPECT_STDOUT_LINE: ~Guard 2
// EXPECT_STDOUT_LINE: ~Base 2
// EXPECT_STDOUT_LINE: ~Derived 1
// EXPECT_STDOUT_LINE: ~Guard 1
// EXPECT_STDOUT_LINE: ~Base 1
// EXPECT_STDOUT_LINE: ~Derived 20
// EXPECT_STDOUT_LINE: ~Guard 20
// EXPECT_STDOUT_LINE: ~Base 20
#include <cstdio>

int next_seq = 1;

class Guard {
    int id;
public:
    Guard(int v = 0) : id(v) {}
    ~Guard() { printf("~Guard %d\n", id); }
};

class Base {
protected:
    int bid;
public:
    Base(int v = 0) : bid(v) {}
    virtual ~Base() { printf("~Base %d\n", bid); }
};

class Derived : public Base {
    Guard g;
public:
    Derived() : Base(next_seq), g(next_seq) { ++next_seq; }
    Derived(int v) : Base(v), g(v) {}
    ~Derived() override { printf("~Derived %d\n", bid); }
};

int main() {
    Base* p = new Derived(10);
    delete p;

    Derived* arr = new Derived[2];
    delete[] arr;

    {
        Derived d(20);
    }

    return 0;
}
