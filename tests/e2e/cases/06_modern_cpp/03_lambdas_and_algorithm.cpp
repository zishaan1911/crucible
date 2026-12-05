// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: immediate: 25
// EXPECT_STDOUT_LINE: captures: 10 25 2.5
// EXPECT_STDOUT_LINE: mutable: 11 10
// EXPECT_STDOUT_LINE: raii: 3 30
// EXPECT_STDOUT_LINE: sorted: 1 2 4 5 8
// EXPECT_STDOUT_LINE: desc: 8 5 4 2 1
// EXPECT_STDOUT_LINE: algo: 2 5 1 8 3 4
#include <algorithm>
#include <iostream>
#include <vector>

int main() {
    int imm = [](int a, int b) { return a * a + b * b; }(3, 4);
    std::cout << "immediate: " << imm << "\n";

    int base = 10;
    int acc = 5;
    auto by_val = [base](int d) { return base + d; };
    auto by_ref = [&](int d) { acc += d; };
    by_ref(20);
    auto with_ret = [](int n) -> double { return n / 2.0; };
    std::cout << "captures: " << by_val(0) << " " << acc << " " << with_ret(5) << "\n";

    int m = 10;
    auto mut_lam = [m]() mutable {
        m += 1;
        return m;
    };
    std::cout << "mutable: " << mut_lam() << " " << m << "\n";

    std::vector<int> captured_vec;
    captured_vec.push_back(10);
    captured_vec.push_back(20);
    captured_vec.push_back(30);
    auto vec_reader = [captured_vec]() { return captured_vec.back(); };
    std::cout << "raii: " << captured_vec.size() << " " << vec_reader() << "\n";

    std::vector<int> nums;
    nums.push_back(5);
    nums.push_back(1);
    nums.push_back(8);
    nums.push_back(2);
    nums.push_back(4);

    std::sort(nums.begin(), nums.end());
    std::cout << "sorted:";
    std::for_each(nums.begin(), nums.end(), [](int v) { std::cout << " " << v; });
    std::cout << "\n";

    std::sort(nums.begin(), nums.end(), [](int a, int b) { return a > b; });
    std::cout << "desc:";
    for (int v : nums) {
        std::cout << " " << v;
    }
    std::cout << "\n";

    int threshold = 4;
    int cnt_gt = std::count_if(nums.begin(), nums.end(),
                               [=](int v) { return v > threshold; });
    int* found = std::find(nums.begin(), nums.end(), 4);
    int found_val = (found != nums.end()) ? *found : -1;
    std::cout << "algo: " << cnt_gt << " " << std::min(5, 9) << " " << std::min(1, 3) << " "
              << std::max(3, 8) << " " << 3 << " " << found_val << "\n";
    return 0;
}
