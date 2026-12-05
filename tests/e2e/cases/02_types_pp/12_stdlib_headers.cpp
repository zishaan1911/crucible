// EXPECT_EXIT: 25
// EXPECT_STDOUT_LINE: len=8 cmp=0
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

int main() {
    int32_t* buf = static_cast<int32_t*>(malloc(sizeof(int32_t) * 4));
    memset(buf, 0, sizeof(int32_t) * 4);
    buf[0] = 5;
    buf[1] = 7;
    buf[2] = abs(-13);

    const char* s = "crucible";
    uint64_t len = strlen(s);
    int cmp = strcmp(s, "crucible");
    printf("len=%llu cmp=%d\n", len, cmp);

    int res = buf[0] + buf[1] + buf[2]; // 5 + 7 + 13 = 25
    free(buf);
    return res;
}
