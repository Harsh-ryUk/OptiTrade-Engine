#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>

#include "optitrade/core/slab_pool.hpp"
#include "optitrade/core/types.hpp"

namespace optitrade::book {

struct Level {
    Price price{};
    Qty qty{};
    std::uint32_t orders{};

    friend constexpr bool operator==(const Level&, const Level&) = default;
};

namespace detail {

struct LevelEntry {
    Level lv;
    std::uint64_t id{};
};

// All instruments share this fixed-capacity arena. Each side owns an AVL root;
// the tree holds levels below its contiguous cache. Handles and level ids survive
// rotations and promotion into the cache. Construction is the only allocation.
// There can be no more price levels than live orders, so max_orders nodes suffice.
class LevelPool {
public:
    using Handle = std::uint32_t;
    static constexpr Handle kNull = SlabPool<int>::kNull;

    explicit LevelPool(std::size_t capacity) : nodes_(capacity) {}

    std::size_t size() const noexcept { return nodes_.size(); }
    std::uint32_t count(Handle root) const noexcept { return root == kNull ? 0 : nodes_[root].count; }

    LevelEntry* find(Handle root, Price price) noexcept {
        while (root != kNull) {
            Node& n = nodes_[root];
            if (price == n.entry.lv.price) return &n.entry;
            root = price < n.entry.lv.price ? n.left : n.right;
        }
        return nullptr;
    }
    const LevelEntry* find(Handle root, Price price) const noexcept {
        return const_cast<LevelPool*>(this)->find(root, price);
    }

    bool insert(Handle& root, const LevelEntry& entry) noexcept {
        const Handle h = nodes_.allocate();
        if (h == kNull) return false;
        nodes_[h].entry = entry;
        root = insert_at(root, h);
        return true;
    }

    void erase(Handle& root, Price price) noexcept { root = erase_at(root, price); }

    // Zero-based ascending price rank. The caller checks rank < count(root).
    const LevelEntry& at(Handle root, std::size_t rank) const noexcept {
        for (;;) {
            const Node& n = nodes_[root];
            const auto left = count(n.left);
            if (rank == left) return n.entry;
            if (rank < left) root = n.left;
            else { rank -= left + 1; root = n.right; }
        }
    }

    LevelEntry pop_best(Handle& root, Side side) noexcept {
        const LevelEntry entry = at(root, side == Side::buy ? count(root) - 1 : 0);
        erase(root, entry.lv.price);
        return entry;
    }

    void clear(Handle root) noexcept {
        if (root == kNull) return;
        const Handle left = nodes_[root].left, right = nodes_[root].right;
        clear(left);
        clear(right);
        nodes_.release(root);
    }

private:
    struct Node {
        LevelEntry entry{};
        Handle left{kNull}, right{kNull};
        std::uint32_t count{1};
        std::uint8_t height{1};
    };

    int height(Handle h) const noexcept { return h == kNull ? 0 : nodes_[h].height; }
    void update(Handle h) noexcept {
        Node& n = nodes_[h];
        n.height = static_cast<std::uint8_t>(1 + std::max(height(n.left), height(n.right)));
        n.count = 1 + count(n.left) + count(n.right);
    }
    Handle rotate_left(Handle h) noexcept {
        const Handle r = nodes_[h].right;
        nodes_[h].right = nodes_[r].left;
        nodes_[r].left = h;
        update(h);
        update(r);
        return r;
    }
    Handle rotate_right(Handle h) noexcept {
        const Handle l = nodes_[h].left;
        nodes_[h].left = nodes_[l].right;
        nodes_[l].right = h;
        update(h);
        update(l);
        return l;
    }
    Handle balance(Handle h) noexcept {
        update(h);
        Node& n = nodes_[h];
        if (height(n.left) - height(n.right) > 1) {
            if (height(nodes_[n.left].left) < height(nodes_[n.left].right)) n.left = rotate_left(n.left);
            return rotate_right(h);
        }
        if (height(n.right) - height(n.left) > 1) {
            if (height(nodes_[n.right].right) < height(nodes_[n.right].left)) n.right = rotate_right(n.right);
            return rotate_left(h);
        }
        return h;
    }
    Handle insert_at(Handle root, Handle h) noexcept {
        if (root == kNull) return h;
        Node& n = nodes_[root];
        if (nodes_[h].entry.lv.price < n.entry.lv.price) n.left = insert_at(n.left, h);
        else n.right = insert_at(n.right, h);
        return balance(root);
    }
    Handle erase_at(Handle root, Price price) noexcept {
        if (root == kNull) return root;
        Node& n = nodes_[root];
        if (price < n.entry.lv.price) n.left = erase_at(n.left, price);
        else if (price > n.entry.lv.price) n.right = erase_at(n.right, price);
        else {
            if (n.left == kNull || n.right == kNull) {
                const Handle child = n.left == kNull ? n.right : n.left;
                nodes_.release(root);
                return child;
            }
            n.entry = at(n.right, 0);
            n.right = erase_at(n.right, n.entry.lv.price);
        }
        return balance(root);
    }

    SlabPool<Node> nodes_;
};

}  // namespace detail
}  // namespace optitrade::book
