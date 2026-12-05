// EXPECT_EXIT: 47
void swap_ints(int& a, int& b) {
    int tmp = a;
    a = b;
    b = tmp;
}

int& pick_max(int& a, int& b) {
    return (a > b) ? a : b;
}

int add_const_ref(const int& x, const int& y) {
    return x + y;
}

int main() {
    int x = 10, y = 25;
    swap_ints(x, y); // x=25, y=10
    pick_max(x, y) += 5; // x=30
    const int& cr = x + 7; // 37
    return add_const_ref(10, y) + cr - 10; // (10+10) + 37 - 10 = 47
}
