// EXPECT_EXIT: 47
#define BASE 10
#define MUL_ADD(x, y, z) ((x) * (y) + (z))
#define MK_VAR(prefix, num) prefix##num

int main() {
    int MK_VAR(val_, 1) = MUL_ADD(BASE, 2, 5); // 25
    int bonus = 0;

#ifdef __CPPC__
    bonus += 10;
#else
    bonus += 999;
#endif

#if defined(BASE) && (BASE == 5)
    bonus += 500;
#elif defined(BASE) && (BASE == 10)
    bonus += 7;
#else
    bonus += 600;
#endif

#undef BASE
#ifndef BASE
    bonus += 5;
#endif

    return val_1 + bonus; // 25 + 10 + 7 + 5 = 47
}
