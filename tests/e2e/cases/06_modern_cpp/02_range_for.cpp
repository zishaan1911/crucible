// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: arr: 2 4 6 8
// EXPECT_STDOUT_LINE: vec_mut: 10 20 30 40
// EXPECT_STDOUT_LINE: flow: 40
// EXPECT_STDOUT_LINE: nested: 3 30 2 200
#include <iostream>
#include <vector>

int main() {
    int arr[4] = {1, 2, 3, 4};
    for (auto& x : arr) {
        x *= 2;
    }
    std::cout << "arr:";
    for (int v : arr) {
        std::cout << " " << v;
    }
    std::cout << "\n";

    std::vector<int> vec;
    vec.push_back(5);
    vec.push_back(10);
    vec.push_back(15);
    vec.push_back(20);
    for (auto& x : vec) {
        x *= 2;
    }
    std::cout << "vec_mut:";
    for (const auto& x : vec) {
        std::cout << " " << x;
    }
    std::cout << "\n";

    int sum = 0;
    for (int x : vec) {
        if (x == 20) continue;
        sum += x;
        if (x == 30) break;
    }
    std::cout << "flow: " << sum << "\n";

    std::vector<std::vector<int>> grid;
    std::vector<int> r1;
    r1.push_back(10);
    r1.push_back(20);
    r1.push_back(30);
    std::vector<int> r2;
    r2.push_back(100);
    r2.push_back(200);
    grid.push_back(r1);
    grid.push_back(r2);

    std::cout << "nested:";
    for (auto row : grid) {
        std::cout << " " << row.size() << " " << row.back();
    }
    std::cout << "\n";
    return 0;
}
