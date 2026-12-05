// EXPECT_COMPILE_ERROR
int foo(int a, double b) {
    return a + (int)b;
}

int foo(double a, int b) {
    return (int)a + b;
}

int main() {
    return foo(1, 2); // ambiguous: both require 1 int->double conversion
}
