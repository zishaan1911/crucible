// EXPECT_EXIT: 0
#include <memory>
#include <utility>
#include <vector>

int g_alive = 0;

struct Node {
    int id;
    int val;
    Node(int i, int v) : id(i), val(v) { ++g_alive; }
    ~Node() { --g_alive; }
    int sum() const { return id + val; }
};

int main() {
    {
        std::unique_ptr<Node> p = std::make_unique<Node>(3, 40);
        if (!p) return 1;
        if (g_alive != 1) return 2;
        if (p->id != 3 || p->val != 40 || p->sum() != 43) return 3;
        if ((*p).sum() != 43) return 4;

        std::unique_ptr<Node> q = std::move(p);
        if (!(!p)) return 5;
        if (!q || q->sum() != 43) return 6;
        if (g_alive != 1) return 7;

        Node* raw = q.release();
        if (!(!q) || raw->val != 40) return 8;
        delete raw;
        if (g_alive != 0) return 9;

        q.reset(new Node(1, 2));
        if (g_alive != 1 || q->sum() != 3) return 10;
        q.reset();
        if (g_alive != 0 || !(!q)) return 11;

        std::vector<std::unique_ptr<Node>> list;
        for (int i = 0; i < 6; ++i) {
            list.push_back(std::make_unique<Node>(i, i * 10));
        }
        if (g_alive != 6 || list.size() != 6) return 12;
        if (list[5]->sum() != 55) return 13;
    }
    if (g_alive != 0) return 14;
    return 0;
}
