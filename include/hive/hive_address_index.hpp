// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
// Copyright (c) 2026 Matthew Jones
// hive_address_index.hpp — an index of blocks ordered by address, for a portable
// get_iterator() in O(log B) (namespace mmj::containers::detail).
//
// Used by hive_simple. Turning an element pointer into an iterator means finding the block
// whose slots hold it. The index keeps the blocks in a binary search tree ordered by the
// address of their first slot, compared with std::less, which gives a strict total order over
// all pointers (the built-in < does not, between pointers into different allocations). The
// block holding p is then the one with the greatest start address not after p: a search of
// O(log B) steps for B blocks. It needs no assumption about how pointers convert to integers,
// and no change to the block layout, so it is the portable counterpart of the markers in
// hive.hpp, which take one memory read but assume a flat address space.
//
// The tree is a scapegoat tree (Galperin and Rivest, 1993), chosen because it is the
// simplest balanced tree to make intrusive: each block carries just a left and a right link,
// with no colour, height or priority. Its height stays within log base 3/2 of the number of
// blocks, so a search is O(log B) in the worst case. An insertion that would make the tree
// too deep rebuilds the smallest subtree that restores the bound; an erasure that shrinks the
// tree far below its largest size rebuilds the whole tree. Both are O(log B) amortised.
//
// The index changes only when a block is allocated or freed (or moves between hives), never
// when an element is inserted or erased, so element insertion and erasure keep their
// constant bounds: an update touches no element ([container.requirements.pre]).
//
// The Node type provides two links, `index_left` and `index_right`, of type Link (a raw
// pointer, or the allocator's pointer type for fancy-pointer allocators). Key(node) returns the
// address the node is ordered by, as a const std::byte*. Nothing here allocates, and every
// operation is noexcept.
#ifndef MMJ_HIVE_ADDRESS_INDEX_HPP
#define MMJ_HIVE_ADDRESS_INDEX_HPP

#include <array>
#include <cstddef>
#include <functional>
#include <utility>

namespace mmj::containers::detail {

/// @brief An intrusive scapegoat tree of blocks ordered by address with std::less: hive_simple's O(log B) get_iterator() index.
template <class Node, class Link, class Key>
class address_index {
public:
    address_index() noexcept = default;
    address_index(const address_index&) = delete;
    address_index& operator=(const address_index&) = delete;

    /// @brief The number of nodes in the index.
    std::size_t size() const noexcept { return n_; }

    /// @brief The node with the greatest key not after p, or nullptr if every key is after p.
    Node* floor(const std::byte* p) const noexcept {
        Node* best = nullptr;
        for (Node* t = root_; t;) {
            if (lt(p, Key{}(t))) {
                t = t->index_left;
            } else {
                best = t;
                t = t->index_right;
            }
        }
        return best;
    }

    /// @brief Adds x, whose key must not already be in the index.
    void insert(Node* x) noexcept {
        x->index_left = nullptr;
        x->index_right = nullptr;
        ++n_;
        if (n_ > max_n_) {
            max_n_ = n_;
        }
        if (!root_) {
            root_ = x;
            return;
        }
        // Walk down, remembering the path, and attach x as a leaf.
        std::array<Node*, kMaxDepth> path;
        std::size_t depth = 0;
        for (Node* t = root_;;) {
            path[depth++] = t;
            Link& child = lt(Key{}(x), Key{}(t)) ? t->index_left : t->index_right;
            if (!child) {
                child = x;
                break;
            }
            t = child;
        }
        if (depth <= height_bound(n_)) {
            return;
        }
        // Too deep: walk back up to the scapegoat, the lowest ancestor whose child on the path
        // holds more than 2/3 of its subtree, and rebuild that subtree perfectly balanced.
        std::size_t below = 1;  // size of the subtree on the path under path[i]
        Node* child = x;
        for (std::size_t i = depth; i-- > 0;) {
            Node* t = path[i];
            Node* other = static_cast<Node*>(t->index_left) == child ? static_cast<Node*>(t->index_right)
                                                                    : static_cast<Node*>(t->index_left);
            const std::size_t total = below + count(other) + 1;
            if (3 * below > 2 * total) {
                Node* rebuilt = rebuild(t, total);
                if (i == 0) {
                    root_ = rebuilt;
                } else if (static_cast<Node*>(path[i - 1]->index_left) == t) {
                    path[i - 1]->index_left = rebuilt;
                } else {
                    path[i - 1]->index_right = rebuilt;
                }
                return;
            }
            below = total;
            child = t;
        }
    }

    /// @brief Removes x, which must be in the index.
    void erase(Node* x) noexcept {
        // Find the link that points at x.
        Link* at = &root_;
        while (static_cast<Node*>(*at) != x) {
            Node* t = *at;
            at = lt(Key{}(x), Key{}(t)) ? &t->index_left : &t->index_right;
        }
        if (!x->index_left) {
            *at = x->index_right;
        } else if (!x->index_right) {
            *at = x->index_left;
        } else {
            // Two children: x's successor, the leftmost node of its right subtree, takes its place.
            Link* s_at = &x->index_right;
            while (static_cast<Node*>(*s_at)->index_left) {
                s_at = &static_cast<Node*>(*s_at)->index_left;
            }
            Node* s = *s_at;
            *s_at = s->index_right;
            s->index_left = x->index_left;
            s->index_right = x->index_right;
            *at = s;
        }
        x->index_left = nullptr;
        x->index_right = nullptr;
        --n_;
        if (3 * n_ < 2 * max_n_) {
            root_ = rebuild(root_, n_);
            max_n_ = n_;
        }
    }

    /// @brief Moves the nodes of `from` for which move(node) is true into this index, keeping the rest in `from`.
    ///
    /// Both indexes are rebuilt, so this takes time linear in the nodes of both.
    template <class Pred>
    void take_from(address_index& from, Pred move) noexcept {
        Node* mine = flatten(root_, nullptr);
        Node* theirs = flatten(from.root_, nullptr);
        // Merge the two sorted lists into one for this index, and one of what stays.
        Node* kept_head = nullptr;
        Link* kept_tail = nullptr;
        Node* merged_head = nullptr;
        Link* merged_tail = nullptr;
        std::size_t kept = 0;
        std::size_t merged = n_;
        auto append = [](Node*& head, Link*& tail, Node* t) {
            if (tail) {
                *tail = t;
            } else {
                head = t;
            }
            tail = &t->index_right;
        };
        while (mine || theirs) {
            Node* t;
            if (theirs && !move(theirs)) {
                t = theirs;
                theirs = theirs->index_right;
                append(kept_head, kept_tail, t);
                ++kept;
                continue;
            }
            if (!theirs || (mine && lt(Key{}(mine), Key{}(theirs)))) {
                t = mine;
                mine = mine->index_right;
            } else {
                t = theirs;
                theirs = theirs->index_right;
                ++merged;
            }
            append(merged_head, merged_tail, t);
        }
        if (kept_tail) {
            *kept_tail = nullptr;
        }
        if (merged_tail) {
            *merged_tail = nullptr;
        }
        root_ = build(merged, merged_head);
        n_ = max_n_ = merged;
        from.root_ = build(kept, kept_head);
        from.n_ = from.max_n_ = kept;
    }

    /// @brief Exchanges the contents of two indexes.
    void swap(address_index& o) noexcept {
        using std::swap;
        swap(root_, o.root_);
        swap(n_, o.n_);
        swap(max_n_, o.max_n_);
    }

    /// @brief Takes o's nodes, leaving o empty.
    void steal(address_index& o) noexcept {
        root_ = std::exchange(o.root_, nullptr);
        n_ = std::exchange(o.n_, 0);
        max_n_ = std::exchange(o.max_n_, 0);
    }

    /// @brief The height of the tree, for tests.
    std::size_t height() const noexcept { return height_of(root_); }

private:
    // log base 3/2 of 2^64 is under 110, so no path is longer than this.
    static constexpr std::size_t kMaxDepth = 128;

    Link root_ = nullptr;
    std::size_t n_ = 0;
    std::size_t max_n_ = 0;  // the most nodes since the last full rebuild

    static bool lt(const std::byte* a, const std::byte* b) noexcept {
        return std::less<const std::byte*>{}(a, b);
    }

    // The deepest a node may be in a tree of n nodes: floor(log base 3/2 of n).
    static std::size_t height_bound(std::size_t n) noexcept {
        std::size_t h = 0;
        for (double v = 1.5; v <= double(n); v *= 1.5) {
            ++h;
        }
        return h;
    }

    static std::size_t count(Node* t) noexcept {
        return t ? count(t->index_left) + 1 + count(t->index_right) : 0;
    }
    static std::size_t height_of(Node* t) noexcept {
        if (!t) {
            return 0;
        }
        const std::size_t l = height_of(t->index_left), r = height_of(t->index_right);
        return 1 + (l > r ? l : r);
    }

    // Turns the subtree t into a sorted list linked through index_right, followed by rest.
    // The recursion is as deep as the subtree, which the height bound keeps small.
    static Node* flatten(Node* t, Node* rest) noexcept {
        if (!t) {
            return rest;
        }
        t->index_right = flatten(t->index_right, rest);
        Node* left = t->index_left;
        t->index_left = nullptr;
        return flatten(left, t);
    }

    // Builds a perfectly balanced tree from the first n nodes of the list, advancing list.
    static Node* build(std::size_t n, Node*& list) noexcept {
        if (n == 0) {
            return nullptr;
        }
        Node* left = build((n - 1) / 2, list);
        Node* root = list;
        list = root->index_right;
        root->index_left = left;
        root->index_right = build(n - 1 - (n - 1) / 2, list);
        return root;
    }
    static Node* build(std::size_t n, Node*&& list) noexcept { return build(n, list); }

    // Rebuilds the subtree t of n nodes perfectly balanced, and returns its new root.
    static Node* rebuild(Node* t, std::size_t n) noexcept {
        Node* list = flatten(t, nullptr);
        return build(n, list);
    }
};

}  // namespace mmj::containers::detail

#endif  // MMJ_HIVE_ADDRESS_INDEX_HPP
