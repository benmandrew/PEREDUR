#include "spectra/formulas.hpp"

#include <algorithm>
#include <cassert>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace spectra::internal {

Formulas::Formulas() {
    m_true = make({Op::True, {}, 0, {}});
    m_false = make({Op::False, {}, 0, {}});
}

Fid Formulas::make(Node node) {
    std::vector<std::uint32_t> kids;
    kids.reserve(node.m_kids.size());
    for (const Fid kid : node.m_kids) {
        kids.push_back(kid.m_id);
    }
    Key key{node.m_op, node.m_name, node.m_step, std::move(kids)};
    const auto found = m_index.find(key);
    if (found != m_index.end()) {
        return found->second;
    }
    const Fid fid{static_cast<std::uint32_t>(m_nodes.size())};
    m_nodes.push_back(std::move(node));
    m_index.emplace(std::move(key), fid);
    return fid;
}

Fid Formulas::atom(const std::string& name, int step) {
    return make({Op::Ap, name, step, {}});
}

Fid Formulas::neg(Fid arg) {
    if (arg == m_true) {
        return m_false;
    }
    if (arg == m_false) {
        return m_true;
    }
    const Node& node = m_nodes[arg.m_id];
    if (node.m_op == Op::Not) {
        return node.m_kids[0];
    }
    return make({Op::Not, {}, 0, {arg}});
}

Fid Formulas::nary(Op oper, const std::vector<Fid>& items) {
    const Fid unit = oper == Op::And ? m_true : m_false;
    const Fid zero = oper == Op::And ? m_false : m_true;
    std::vector<Fid> flat;
    std::set<Fid> seen;
    for (const Fid item : items) {
        const Node& node = m_nodes[item.m_id];
        const std::vector<Fid> parts =
            node.m_op == oper ? node.m_kids : std::vector<Fid>{item};
        for (const Fid part : parts) {
            if (part == zero) {
                return zero;
            }
            if (part == unit || seen.count(part) != 0) {
                continue;
            }
            seen.insert(part);
            flat.push_back(part);
        }
    }
    for (const Fid part : flat) {
        if (seen.count(neg(part)) != 0) {
            return zero;
        }
    }
    if (flat.empty()) {
        return unit;
    }
    if (flat.size() == 1) {
        return flat.front();
    }
    return make({oper, {}, 0, std::move(flat)});
}

Fid Formulas::conj(const std::vector<Fid>& items) {
    return nary(Op::And, items);
}

Fid Formulas::disj(const std::vector<Fid>& items) {
    return nary(Op::Or, items);
}

Fid Formulas::iff(Fid lhs, Fid rhs) {
    if (lhs == rhs) {
        return m_true;
    }
    if (lhs == m_true) {
        return rhs;
    }
    if (rhs == m_true) {
        return lhs;
    }
    if (lhs == m_false) {
        return neg(rhs);
    }
    if (rhs == m_false) {
        return neg(lhs);
    }
    if (neg(lhs) == rhs) {
        return m_false;
    }
    return make({Op::Iff, {}, 0, {lhs, rhs}});
}

Fid Formulas::imp(Fid lhs, Fid rhs) {
    if (lhs == m_false || rhs == m_true || lhs == rhs) {
        return m_true;
    }
    if (lhs == m_true) {
        return rhs;
    }
    if (rhs == m_false) {
        return neg(lhs);
    }
    return make({Op::Imp, {}, 0, {lhs, rhs}});
}

bool Formulas::is_temporal(Fid arg) {
    const auto found = m_temporal.find(arg.m_id);
    if (found != m_temporal.end()) {
        return found->second;
    }
    const Node& node = m_nodes[arg.m_id];
    bool out = false;
    if (node.m_op == Op::Ap) {
        out = node.m_step > 0;
    } else {
        const std::vector<Fid> kids = node.m_kids;
        out = std::any_of(kids.begin(), kids.end(),
                          [this](Fid kid) { return is_temporal(kid); });
    }
    m_temporal.emplace(arg.m_id, out);
    return out;
}

std::set<std::pair<std::string, int>> Formulas::timed_atoms(Fid arg) const {
    std::set<std::pair<std::string, int>> out;
    std::set<Fid> seen;
    std::vector<Fid> todo{arg};
    while (!todo.empty()) {
        const Fid next = todo.back();
        todo.pop_back();
        if (!seen.insert(next).second) {
            continue;
        }
        const Node& node = m_nodes[next.m_id];
        if (node.m_op == Op::Ap) {
            out.emplace(node.m_name, node.m_step);
        }
        todo.insert(todo.end(), node.m_kids.begin(), node.m_kids.end());
    }
    return out;
}

std::set<std::string> Formulas::atoms(Fid arg) const {
    std::set<std::string> out;
    for (const auto& [name, step] : timed_atoms(arg)) {
        out.insert(name);
    }
    return out;
}

Fid Formulas::substitute(
    Fid arg, const std::function<Fid(const std::string&, int)>& replace) {
    std::map<std::uint32_t, Fid> done;
    const std::function<Fid(Fid)> walk = [&](Fid fid) {
        const auto found = done.find(fid.m_id);
        if (found != done.end()) {
            return found->second;
        }
        // Copied, since replace and the builders grow m_nodes.
        const Node node = m_nodes[fid.m_id];
        std::vector<Fid> kids;
        kids.reserve(node.m_kids.size());
        for (const Fid kid : node.m_kids) {
            kids.push_back(walk(kid));
        }
        Fid out = fid;
        switch (node.m_op) {
            case Op::True:
            case Op::False:
                break;
            case Op::Ap:
                out = replace(node.m_name, node.m_step);
                break;
            case Op::Not:
                out = neg(kids[0]);
                break;
            case Op::And:
                out = conj(kids);
                break;
            case Op::Or:
                out = disj(kids);
                break;
            case Op::Iff:
                out = iff(kids[0], kids[1]);
                break;
            case Op::Imp:
                out = imp(kids[0], kids[1]);
                break;
        }
        done.emplace(fid.m_id, out);
        return out;
    };
    return walk(arg);
}

void Formulas::render_into(Fid arg, Formula::Builder& out) const {
    const Node& node = m_nodes[arg.m_id];
    switch (node.m_op) {
        case Op::True:
            out.push(Formula::make_atom("true"));
            return;
        case Op::False:
            out.push(Formula::make_atom("false"));
            return;
        case Op::Ap:
            out.push(Formula::make_atom(node.m_name));
            for (int i = 0; i < node.m_step; ++i) {
                out.unary(Formula::Kind::Next);
            }
            return;
        case Op::Not:
            render_into(node.m_kids[0], out);
            out.unary(Formula::Kind::Not);
            return;
        case Op::And:
        case Op::Or: {
            const Formula::Kind kind =
                node.m_op == Op::And ? Formula::Kind::And : Formula::Kind::Or;
            render_into(node.m_kids[0], out);
            for (std::size_t i = 1; i < node.m_kids.size(); ++i) {
                render_into(node.m_kids[i], out);
                out.binary(kind);
            }
            return;
        }
        case Op::Iff:
        case Op::Imp:
            render_into(node.m_kids[0], out);
            render_into(node.m_kids[1], out);
            out.binary(node.m_op == Op::Iff ? Formula::Kind::Iff
                                            : Formula::Kind::Implies);
            return;
    }
}

Formula Formulas::render(Fid arg) const {
    Formula::Builder out;
    render_into(arg, out);
    assert(out.size() == 1);
    return out.pop();
}

}  // namespace spectra::internal
