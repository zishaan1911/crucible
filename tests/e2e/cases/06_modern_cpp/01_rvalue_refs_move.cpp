// EXPECT_EXIT: 0
#include <utility>

int g_copies = 0;
int g_moves = 0;
int g_dtors = 0;

int classify(int& x) { return 1; }
int classify(const int& x) { return 2; }
int classify(int&& x) { return 3; }

struct Buffer {
    int* data;
    int len;

    Buffer(int n, int val) : data(new int[n]), len(n) {
        for (int i = 0; i < n; ++i) data[i] = val;
    }

    Buffer(const Buffer& other) : data(new int[other.len]), len(other.len) {
        ++g_copies;
        for (int i = 0; i < len; ++i) data[i] = other.data[i];
    }

    Buffer(Buffer&& other) : data(other.data), len(other.len) {
        ++g_moves;
        other.data = nullptr;
        other.len = 0;
    }

    Buffer& operator=(const Buffer& other) {
        if (this != &other) {
            ++g_copies;
            delete[] data;
            len = other.len;
            data = new int[len];
            for (int i = 0; i < len; ++i) data[i] = other.data[i];
        }
        return *this;
    }

    Buffer& operator=(Buffer&& other) {
        if (this != &other) {
            ++g_moves;
            delete[] data;
            data = other.data;
            len = other.len;
            other.data = nullptr;
            other.len = 0;
        }
        return *this;
    }

    ~Buffer() {
        ++g_dtors;
        delete[] data;
    }
};

Buffer make_buf(int v) {
    Buffer tmp(3, v);
    return std::move(tmp);
}

int main() {
    int a = 10;
    const int ca = 20;
    if (classify(a) != 1) return 1;
    if (classify(ca) != 2) return 2;
    if (classify(30) != 3) return 3;
    if (classify(std::move(a)) != 3) return 4;

    {
        Buffer b1(4, 7);
        Buffer b2 = std::move(b1);
        if (b1.data != nullptr || b1.len != 0) return 5;
        if (b2.len != 4 || b2.data[0] != 7 || b2.data[3] != 7) return 6;
        if (g_copies != 0 || g_moves != 1) return 7;

        Buffer b3(2, 9);
        b3 = std::move(b2);
        if (b2.data != nullptr || b3.len != 4 || b3.data[1] != 7) return 8;
        if (g_copies != 0 || g_moves != 2) return 9;

        Buffer b4 = make_buf(42);
        if (b4.len != 3 || b4.data[2] != 42) return 10;
        if (g_copies != 0) return 11;

        std::swap(b3, b4);
        if (b3.data[0] != 42 || b4.data[0] != 7) return 12;
        if (g_copies != 0) return 13;
    }

    return 0;
}
