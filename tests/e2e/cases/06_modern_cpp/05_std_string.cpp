// EXPECT_EXIT: 0
#include <string>
#include <utility>

int main() {
    std::string empty;
    if (!empty.empty() || empty.size() != 0) return 1;

    std::string a = "Hello";
    std::string b(" World");
    if (a.size() != 5 || b.length() != 6) return 2;

    std::string c = a + b;
    if (c != "Hello World") return 3;
    if (!(c == "Hello World")) return 4;

    c += '!';
    if (c != "Hello World!" || c.size() != 12) return 5;
    if (c[0] != 'H' || c[11] != '!') return 6;

    std::string sub = c.substr(6, 5);
    if (sub != "World") return 7;

    if (c.find("World") != 6) return 8;
    if (c.find('!') != 11) return 9;
    if (c.find("xyz") != std::string::npos()) return 10;

    std::string d = std::move(c);
    if (d != "Hello World!" || !c.empty()) return 11;

    std::string e(4, 'x');
    if (e != "xxxx") return 12;
    e.pop_back();
    if (e != "xxx") return 13;

    if (!(std::string("abc") < std::string("abd"))) return 14;

    return 0;
}
