// EXPECT_COMPILE_ERROR
int main() {
    int x = 10;
    auto bad = []() { return x + 1; };
    return bad();
}
