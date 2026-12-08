// EXPECT_EXIT: 0
#include <utility>
#include <vector>

struct Tracked {
    int val;
    static int copies() {
        static int c = 0;
        return c;
    }
    Tracked() : val(0) {}
    Tracked(int v) : val(v) {}
    Tracked(Tracked&& o) : val(o.val) { o.val = -1; }
    Tracked& operator=(Tracked&& o) {
        val = o.val;
        o.val = -1;
        return *this;
    }
};

int main() {
    std::vector<Tracked> v;
    for (int i = 1; i <= 10; ++i) {
        Tracked t(i * 10);
        v.push_back(std::move(t));
        if (t.val != -1) return 1;
    }
    if (v.size() != 10) return 2;
    if (v[0].val != 10 || v[9].val != 100) return 3;

    std::vector<Tracked> v2 = std::move(v);
    if (!v.empty() || v2.size() != 10) return 4;
    if (v2[4].val != 50) return 5;

    std::vector<Tracked> v3;
    v3 = std::move(v2);
    if (!v2.empty() || v3.size() != 10 || v3[9].val != 100) return 6;

    return 0;
}
