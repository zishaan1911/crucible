// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: val=42 d=3.5 c=! b=true
// EXPECT_STDOUT_LINE: (7, 9)
#include <iostream>

struct Point {
    int x;
    int y;
};

std::ostream& operator<<(std::ostream& os, const Point& p) {
    os << "(" << p.x << ", " << p.y << ")";
    return os;
}

int main() {
    std::cout << "val=" << 42 << " d=" << 3.5 << " c=" << '!' << " b=" << true << std::endl;
    Point pt = {7, 9};
    std::cout << pt << std::endl;
    return 0;
}
