// EXPECT_EXIT: 0
// EXPECT_STDOUT_LINE: swap int: 20 10
// EXPECT_STDOUT_LINE: pair: 0 0 | 3 4 | 10 2.5
// EXPECT_STDOUT_LINE: vec: 6 10 60
// EXPECT_STDOUT_LINE: after pop: 5 50
// EXPECT_STDOUT_LINE: copy/assign: 5 999 5 10
// EXPECT_STDOUT_LINE: swap vecs: 2 100 | 5 999
// EXPECT_STDOUT_LINE: pairs: 3 30 300
// EXPECT_STDOUT_LINE: vvec: 2 3 30 2 200
// EXPECT_STDOUT_LINE: cleared: true 0
#include <iostream>
#include <utility>
#include <vector>

int main() {
    int a = 10;
    int b = 20;
    std::swap(a, b);
    std::cout << "swap int: " << a << " " << b << "\n";

    std::pair<int, int> p0;
    std::pair<int, int> p1(3, 4);
    std::pair<int, double> p2 = std::make_pair(10, 2.5);
    std::cout << "pair: " << p0.first << " " << p0.second << " | "
              << p1.first << " " << p1.second << " | "
              << p2.first << " " << p2.second << "\n";

    std::vector<int> v;
    for (int i = 1; i <= 6; ++i) {
        v.push_back(i * 10);
    }
    std::cout << "vec: " << v.size() << " " << v[0] << " " << v[5] << "\n";

    v.pop_back();
    std::cout << "after pop: " << v.size() << " " << v.back() << "\n";

    std::vector<int> v_copy = v;
    v_copy[0] = 999;
    std::cout << "copy/assign: " << v_copy.size() << " " << v_copy[0] << " "
              << v.size() << " " << v[0] << "\n";

    std::vector<int> v_other;
    v_other.push_back(100);
    v_other.push_back(200);
    std::swap(v_copy, v_other);
    std::cout << "swap vecs: " << v_copy.size() << " " << v_copy[0] << " | "
              << v_other.size() << " " << v_other[0] << "\n";

    std::vector<std::pair<int, int>> pairs;
    for (int i = 1; i <= 3; ++i) {
        pairs.push_back(std::make_pair(i * 10, i * 100));
    }
    std::cout << "pairs: " << pairs.size() << " "
              << pairs[2].first << " " << pairs[2].second << "\n";

    std::vector<std::vector<int>> grid;
    std::vector<int> row1;
    row1.push_back(10);
    row1.push_back(20);
    row1.push_back(30);
    std::vector<int> row2;
    row2.push_back(100);
    row2.push_back(200);
    grid.push_back(row1);
    grid.push_back(row2);
    std::cout << "vvec: " << grid.size() << " "
              << grid[0].size() << " " << grid[0][2] << " "
              << grid[1].size() << " " << grid[1][1] << "\n";

    v.clear();
    std::cout << "cleared: " << v.empty() << " " << v.size() << "\n";
    return 0;
}
