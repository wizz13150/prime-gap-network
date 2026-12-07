// Copyright (c) 2026 The PGN developers. MIT; see COPYING.
#pragma once
// Wallet-settled forks of a display namespace (NC, 7 Dec 2026).
//
// A bind carries both signatures and a withdrawal carries one: the profile key's
// or the miner's. Someone holding only a former profile key can still sign a
// withdrawal on an old link and fork the namespace. Before this rule any fork
// froze the namespace ("conflict") forever. Now, at a fork, the one branch that
// holds a proof signed by the miner's wallet continues. Two such branches, or
// none, still make a conflict. The result depends only on the set of proofs,
// never on their arrival order, so every node reaches the same head.
//
// Pure logic over callbacks: the store supplies reads and writes.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>

namespace pgn::social::display::walletfork {

// marked: this proof or one of its descendants is wallet-signed.
// child: one marked child; children: marked children counted up to 2.
struct Mark {
    bool marked{};
    std::string child;
    uint8_t children{};
};

// Idempotent: registering the same child again changes nothing.
inline bool RegisterMarkedChild(Mark& parent, const std::string& child)
{
    if (child.empty() || parent.child == child) return false;
    if (parent.child.empty()) {
        parent.child = child;
        parent.children = 1;
        return true;
    }
    if (parent.children >= 2) return false;
    parent.children = 2;
    return true;
}

// Marks `id` and climbs towards the root, registering each marked node in its
// parent. Stops at the first ancestor that was already marked: its own place in
// its parent was recorded when it was marked. parent_of returns "" for a root.
template <class Load, class Save, class ParentOf>
void PropagateWalletMark(const std::string& id, Load&& load, Save&& save, ParentOf&& parent_of, size_t limit)
{
    std::string at = id;
    {
        Mark own = load(at);
        if (!own.marked) {
            own.marked = true;
            save(at, own);
        }
    }
    for (size_t steps = 0;; ++steps) {
        if (steps > limit) throw std::runtime_error("Display lineage exceeds its mark limit");
        const std::string parent = parent_of(at);
        if (parent.empty()) return;
        Mark mark = load(parent);
        const bool was_marked = mark.marked;
        const bool registered = RegisterMarkedChild(mark, at);
        mark.marked = true;
        if (registered || !was_marked) save(parent, mark);
        if (was_marked) return;
        at = parent;
    }
}

// Follows the namespace from its root. A node with one child continues to it;
// at a fork, only a single marked child continues. Returns the head, or nullopt
// when a fork stays unresolved. children_of returns {first, second}.
template <class ChildrenOf, class MarkOf>
std::optional<std::string> WalletHead(const std::string& root, ChildrenOf&& children_of, MarkOf&& mark_of, size_t limit)
{
    std::string at = root;
    for (size_t steps = 0; steps <= limit; ++steps) {
        const std::pair<std::string, std::string> children = children_of(at);
        if (children.first.empty()) return at;
        if (children.second.empty()) {
            at = children.first;
            continue;
        }
        const Mark mark = mark_of(at);
        if (mark.children != 1 || mark.child.empty()) return std::nullopt;
        at = mark.child;
    }
    throw std::runtime_error("Display lineage exceeds its walk limit");
}

} // namespace pgn::social::display::walletfork
