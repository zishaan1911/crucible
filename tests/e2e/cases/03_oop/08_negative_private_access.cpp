// EXPECT_COMPILE_ERROR
class Secret {
    int x;
public:
    Secret(int v) : x(v) {}
};

int main() {
    Secret s(10);
    return s.x; // private field access must fail
}
