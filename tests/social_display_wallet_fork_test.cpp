// The Core's wallet-settled fork rule (NC), tried alone: same head for every
// arrival order, a former profile key cannot freeze a renewed profile.
#include <pgn/social_display_wallet_fork.h>
#include <algorithm>
#include <iostream>
#include <map>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace walletfork = pgn::social::display::walletfork;

namespace {
struct Proof {
    std::string id, previous;
    bool wallet{};
};
// Mirrors what the Core store keeps: two children per proof, marks, parents.
struct Model {
    std::map<std::string, std::pair<std::string, std::string>> children;
    std::map<std::string, walletfork::Mark> marks;
    std::map<std::string, std::string> parent;
    std::multimap<std::string, Proof> waiting;
    std::string root;
    bool two_roots{};
    size_t saves{};

    void propagate(const std::string& id)
    {
        walletfork::PropagateWalletMark(
            id, [&](const std::string& at) { return marks[at]; },
            [&](const std::string& at, const walletfork::Mark& mark) { marks[at] = mark; ++saves; },
            [&](const std::string& at) { return parent.at(at); }, parent.size());
    }
    void attach(const Proof& p)
    {
        if (parent.count(p.id)) return;
        parent[p.id] = p.previous;
        children[p.id];
        if (p.previous.empty()) {
            if (root.empty()) root = p.id;
            else two_roots = true;
        } else {
            auto& slot = children[p.previous];
            if (slot.first.empty()) slot.first = p.id;
            else if (slot.first != p.id && slot.second.empty()) slot.second = p.id;
        }
        if (p.wallet) propagate(p.id);
        std::vector<Proof> ready;
        const auto range = waiting.equal_range(p.id);
        for (auto it = range.first; it != range.second; ++it) ready.push_back(it->second);
        waiting.erase(range.first, range.second);
        for (const auto& next : ready) attach(next);
    }
    void admit(const Proof& p)
    {
        if (!p.previous.empty() && !parent.count(p.previous)) waiting.emplace(p.previous, p);
        else attach(p);
    }
    std::string head() const
    {
        if (root.empty()) return "unlinked";
        if (two_roots) return "conflict";
        const auto found = walletfork::WalletHead(
            root, [&](const std::string& at) { return children.at(at); },
            [&](const std::string& at) {
                const auto mark = marks.find(at);
                return mark == marks.end() ? walletfork::Mark{} : mark->second;
            },
            parent.size());
        return found ? *found : "conflict";
    }
};

int checks = 0;
void require(bool okay, const std::string& what)
{
    ++checks;
    if (!okay) throw std::runtime_error("wallet fork check " + std::to_string(checks) + ": " + what);
}
// Every arrival order must end on the same head.
void everyOrder(std::vector<Proof> proofs, const std::string& expected, const std::string& what)
{
    std::sort(proofs.begin(), proofs.end(), [](const Proof& a, const Proof& b) { return a.id < b.id; });
    size_t orders = 0;
    do {
        Model model;
        for (const auto& p : proofs) model.admit(p);
        require(model.waiting.empty(), what + ": a proof never attached");
        require(model.head() == expected, what + ": head " + model.head() + " instead of " + expected);
        // Marking again, as a rebuild does, changes nothing.
        const auto before = model.marks;
        for (const auto& p : proofs) if (p.wallet) model.propagate(p.id);
        require(model.marks.size() == before.size(), what + ": rebuild added marks");
        for (const auto& [id, mark] : before) {
            const auto& now = model.marks.at(id);
            require(now.marked == mark.marked && now.children == mark.children && (mark.children != 1 || now.child == mark.child), what + ": rebuild changed a mark");
        }
        ++orders;
    } while (std::next_permutation(proofs.begin(), proofs.end(), [](const Proof& a, const Proof& b) { return a.id < b.id; }));
    require(orders >= 1, what);
}
} // namespace

int main()
{
    try {
        // A bind is wallet-signed (true). A withdrawal by the profile key is not (false).
        everyOrder({{"b1", "", true}}, "b1", "single bind");
        everyOrder({{"b1", "", true}, {"b2", "b1", true}}, "b2", "linear binds");
        everyOrder({{"b1", "", true}, {"w", "b1", false}}, "w", "profile withdrawal at the head is no fork");

        // The owner renewed (r). The thief, with the old code, withdraws on the old link.
        everyOrder({{"b1", "", true}, {"r", "b1", true}, {"thief", "b1", false}}, "r", "renewal beats a former key");
        everyOrder({{"b1", "", true}, {"r", "b1", true}, {"t1", "b1", false}, {"t2", "b1", false}, {"t3", "b1", false}}, "r", "many thief branches");
        everyOrder({{"b1", "", true}, {"r", "b1", true}, {"t1", "b1", false}, {"t2", "t1", false}}, "r", "a thief chain stays unmarked");

        // The owner once withdrew with the profile key (wd), then bound again and renewed.
        everyOrder({{"b1", "", true}, {"wd", "b1", false}, {"b2", "wd", true}, {"r", "b2", true}, {"t1", "b1", false}, {"t2", "wd", false}},
                   "r", "the branch that holds a wallet proof wins, even after a profile withdrawal");

        // No wallet proof on either side: still a conflict, until the owner binds again.
        everyOrder({{"b1", "", true}, {"wa", "b1", false}, {"wb", "b1", false}}, "conflict", "two profile-only branches");
        everyOrder({{"b1", "", true}, {"wa", "b1", false}, {"wb", "b1", false}, {"b2", "wa", true}}, "b2", "a later bind settles the fork");

        // The wallet signed two branches: nobody can choose for it.
        everyOrder({{"b1", "", true}, {"r1", "b1", true}, {"r2", "b1", true}}, "conflict", "two wallet branches");
        everyOrder({{"b1", "", true}, {"a", "b1", false}, {"c", "a", true}, {"d", "a", true}, {"t", "b1", false}}, "conflict", "a lower wallet fork still conflicts");
        everyOrder({{"b1", "", true}, {"b0", "", true}}, "conflict", "two roots");

        // A bounded walk never loops.
        {
            Model model;
            for (const auto& p : std::vector<Proof>{{"b1", "", true}, {"b2", "b1", true}, {"b3", "b2", true}}) model.admit(p);
            bool thrown = false;
            try {
                walletfork::WalletHead(
                    model.root, [&](const std::string& at) { return model.children.at(at); },
                    [&](const std::string&) { return walletfork::Mark{}; }, 1);
            } catch (const std::runtime_error&) {
                thrown = true;
            }
            require(thrown, "walk limit");
            // Climbing stops at the first marked ancestor: one more bind costs two writes, not one per ancestor.
            const auto before = model.saves;
            model.admit({"b4", "b3", true});
            require(model.saves - before == 2, "mark climb is bounded by the first marked ancestor");
        }
        std::cout << "PASS " << checks << " wallet fork checks: same head in every arrival order, renewal beats a former profile key, unresolved forks still conflict, rebuild idempotent\n";
        return 0;
    } catch (const std::exception& e) {
        std::cerr << e.what() << '\n';
        return 1;
    }
}
