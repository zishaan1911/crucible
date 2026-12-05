// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: 42
// EXPECT_STDOUT_LINE: 100
// EXPECT_STDOUT_LINE: 5 55
// EXPECT_STDOUT_LINE: 77
// EXPECT_STDOUT_LINE: 0 9
#include <iostream>

template <typename T>
class Box {
private:
    T val_;

public:
    Box() : val_() {}
    Box(T v) : val_(v) {}

    T get() const { return val_; }
    void set(T v) { val_ = v; }

    Box combine(const Box& other) const {
        return Box(val_ + other.val_);
    }

    Box operator+(const Box& other) const {
        return Box(val_ + other.val_);
    }
};

template <typename T, int N>
struct Array {
    T data[N];

    int length() const { return N; }
    T sum() const {
        T acc = T();
        for (int i = 0; i < N; ++i) {
            acc = acc + data[i];
        }
        return acc;
    }
};

int main() {
    Box<int> b1(20);
    Box<int> b2(22);
    Box<int> b3 = b1.combine(b2);
    std::cout << b3.get() << "\n";

    b3.set(100);
    std::cout << b3.get() << "\n";

    Array<int, 5> arr;
    for (int i = 0; i < 5; ++i) {
        arr.data[i] = 7 + i * 2;
    }
    std::cout << arr.length() << " " << arr.sum() << "\n";

    Box<Box<int>> nested(Box<int>(77));
    std::cout << nested.get().get() << "\n";

    int z = int();
    int w = int(9);
    std::cout << z << " " << w << "\n";
    return 0;
}
