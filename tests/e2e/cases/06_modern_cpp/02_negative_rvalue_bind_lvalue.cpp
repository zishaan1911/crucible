// EXPECT_COMPILE_ERROR
void take_rref(int&& x) {
    x = 1;
}

int main() {
    int a = 5;
    take_rref(a);
    return a;
}
