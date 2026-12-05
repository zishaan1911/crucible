// EXPECT_COMPILE_ERROR
struct AbstractBase {
    virtual int run() const = 0;
};

int main() {
    AbstractBase obj;
    return 0;
}
