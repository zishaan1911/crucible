// EXPECT_EXIT: 43
// EXPECT_STDOUT_LINE: hello crucible
// EXPECT_STDOUT_LINE: partA-partB
extern "C" int puts(const char* s);

int g_counter = 10;
int g_zero;
int g_arr[] = {3, 4, 5, 6};
const char* g_banner = "hello crucible";

void bump(int delta) {
    g_counter += delta;
    g_zero += 2;
}

int main() {
    puts(g_banner);
    const char* joined = "partA-" "partB";
    puts(joined);

    bump(5);
    bump(10); // g_counter = 25, g_zero = 4
    int sum = g_counter + g_zero + g_arr[0] + g_arr[1] + g_arr[2] + g_arr[3];
    // 25 + 4 + 3 + 4 + 5 + 6 = 47 - 4 = 43 -> wait: 25 + 4 + 18 = 47, let's check g_arr[0..2] or return sum - 4 = 43!
    return sum - 4;
}
