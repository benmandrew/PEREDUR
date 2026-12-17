// mtcount: the number of length-k traces over 2^AP(phi) that satisfy an LTLf
// formula phi, counted on Spot's MTDFA in process.
//
// scripts/similarity.py's semsim counts the same traces from ltlf2dfa's
// --mtdfa-dot output. On the smart-home specifications that output reached
// gigabytes and parsing it in Python took longer than the translation; this
// tool walks the automaton's BDDs directly and writes only the count.
//
// The automaton is the one `ltlf2dfa` builds with its defaults
// (--translation=auto, --minimize=yes, no state names), and AP(phi) is the
// set of atoms its BDDs test, as in similarity.py.
//
// usage: mtcount [-k K] FORMULA
// Prints one JSON line, {"atoms": ["a", "b"], "count": "1234"}, and exits 0;
// a formula Spot cannot parse or translate exits 1 with a message on stderr.
//
// usage: mtcount [-k K] --serve [--cache-nodes N]
// Answers requests, one JSON array a line on stdin, until stdin closes:
//   ["count", F]      F's count, as above. F's automaton is kept in a cache
//                     of at most N BDD nodes (default 10^7), least recently
//                     used out first.
//   ["and", F, G]     the count of (F) & (G), on the product of F's and G's
//                     cached automata; {"missing": [F]} names an operand
//                     not in the cache, to be counted first.
// A request that fails answers {"error": "message"}. Each answer is one line.
// scripts/similarity.py keeps one server for each worker, so the automata of
// a run's original are translated once, and each conjunction semsim needs is
// one product rather than a fresh translation.
#include <bddx.h>

#include <algorithm>
#include <array>
#include <charconv>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <limits>
#include <list>
#include <set>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <spot/tl/parse.hh>
#include <spot/twa/bdddict.hh>
#include <spot/twaalgos/ltlf2dfa.hh>

namespace {
using limb = std::uint64_t;

// Fixed-width unsigned integers of `width` limbs, stored side by side in
// one vector. Counting needs only addition and shifts: a state's v traces
// enter its BDD as v << n, each test halves, and every path tests at most
// n atoms, so no value exceeds 2^(n*k) and no halving drops a bit.
struct numbers {
    unsigned width;
    std::vector<limb> data;

    numbers(std::size_t count, unsigned limbs)
        : width(limbs), data(count * limbs, 0) {}
    limb* at(std::size_t index) { return data.data() + (index * width); }
    void clear() { std::ranges::fill(data, 0); }
};

bool is_zero(const limb* value, unsigned width) {
    return std::all_of(value, value + width,
                       [](limb part) { return part == 0; });
}

// dst += src, where part(i) is the i-th limb of src.
template <typename Part>
void add_parts(limb* dst, unsigned width, Part part) {
    limb carry = 0;
    for (unsigned i = 0; i < width; ++i) {
        const limb sum = dst[i] + carry;
        carry = static_cast<limb>(sum < carry);
        dst[i] = sum + part(i);
        carry += static_cast<limb>(dst[i] < sum);
    }
    if (carry != 0) {
        throw std::overflow_error("count overflows its width");
    }
}

void add(limb* dst, const limb* src, unsigned width) {
    add_parts(dst, width, [src](unsigned idx) { return src[idx]; });
}

// dst += src >> 1
void add_half(limb* dst, const limb* src, unsigned width) {
    add_parts(dst, width, [src, width](unsigned idx) {
        return (src[idx] >> 1U) | (idx + 1 < width ? src[idx + 1] << 63U : 0);
    });
}

// dst += src << shift
void add_shifted(limb* dst, const limb* src, unsigned shift, unsigned width) {
    std::vector<limb> shifted(width, 0);
    const unsigned whole = shift / 64;
    const unsigned rest = shift % 64;
    for (unsigned i = 0; i + whole < width; ++i) {
        shifted[i + whole] |= src[i] << rest;
        if (rest != 0 && i + whole + 1 < width) {
            shifted[i + whole + 1] |= src[i] >> (64 - rest);
        }
    }
    add(dst, shifted.data(), width);
}

std::string decimal(const limb* value, unsigned width) {
    std::vector<limb> rest(value, value + width);
    std::string digits;
    while (!is_zero(rest.data(), width)) {
        // Long division by 10, 32 bits at a time so that the remainder
        // and the next digit fit in 64 bits.
        limb rem = 0;
        for (unsigned i = width; i-- > 0;) {
            const limb high = (rem << 32U) | (rest[i] >> 32U);
            rem = high % 10;
            const limb low = (rem << 32U) | (rest[i] & 0xFFFFFFFFU);
            rem = low % 10;
            rest[i] = ((high / 10) << 32U) | (low / 10);
        }
        digits.push_back(static_cast<char>('0' + rem));
    }
    if (digits.empty()) {
        digits = "0";
    }
    std::ranges::reverse(digits);
    return digits;
}

std::string json_str(const std::string& text) {
    std::ostringstream out;
    out << '"';
    for (const char chr : text) {
        const auto code = static_cast<unsigned char>(chr);
        if (code == '"') {
            out << R"(\")";
        } else if (code == '\\') {
            out << R"(\\)";
        } else if (code < 0x20) {
            std::array<char, 8> buf{};
            std::snprintf(buf.data(), buf.size(), "\\u%04x", code);
            out << buf.data();
        } else {
            out << chr;
        }
    }
    out << '"';
    return out.str();
}

// bin/ltlf2dfa.cc's translation with its default options.
spot::mtdfa_ptr translate(const spot::formula& formula,
                          const spot::bdd_dict_ptr& dict) {
    if (formula.is_quantified()) {
        auto aut = spot::ltlf_to_mtdfa(formula, dict, true, true, true, false);
        aut->names.clear();
        return spot::minimize_mtdfa(aut);
    }
    return spot::ltlf_to_mtdfa_compose(formula, dict, /*minimize*/ true,
                                       /*order_for_aps*/ false,
                                       /*want_names*/ false);
}

// One node of the automaton's BDDs, parents before children.
struct op {
    enum kind_t : std::uint8_t { test, to, reject } kind;
    std::size_t first;   // test: low child; to: destination
    std::size_t second;  // test: high child; to: 1 if accepting
};
// The state after bddtrue, where every trace accepts.
constexpr auto sink = static_cast<std::size_t>(-1);

// The automaton flattened: its nodes in an order with every parent before
// its children, each state's root node, and the atoms its BDDs test.
struct flat {
    std::vector<op> ops;
    std::vector<std::size_t> root;
    std::vector<std::string> atoms;
};

// Every node reachable from the states, inner nodes sorted by level (a BDD
// tests its variables in level order, so parents come first), then leaves.
std::vector<bdd> nodes(const spot::mtdfa_ptr& aut, std::set<int>& vars) {
    std::vector<bdd> inner;
    std::vector<bdd> leaves;
    std::vector<bdd> stack(aut->states.begin(), aut->states.end());
    std::unordered_set<int> seen;
    while (!stack.empty()) {
        const bdd node = stack.back();
        stack.pop_back();
        if (!seen.insert(node.id()).second) {
            continue;
        }
        if (node.id() <= 1 || bdd_is_terminal(node) != 0) {
            leaves.push_back(node);
        } else {
            inner.push_back(node);
            vars.insert(bdd_var(node));
            stack.push_back(bdd_low(node));
            stack.push_back(bdd_high(node));
        }
    }
    std::ranges::stable_sort(inner, [](const bdd& lhs, const bdd& rhs) {
        return bdd_level(lhs) < bdd_level(rhs);
    });
    inner.insert(inner.end(), leaves.begin(), leaves.end());
    return inner;
}

flat flatten(const spot::mtdfa_ptr& aut, const spot::bdd_dict_ptr& dict) {
    flat out;
    std::set<int> vars;
    const std::vector<bdd> order = nodes(aut, vars);
    std::unordered_map<int, std::size_t> index;
    for (std::size_t i = 0; i < order.size(); ++i) {
        index[order[i].id()] = i;
    }
    out.ops.reserve(order.size());
    for (const bdd& node : order) {
        if (node.id() == 0) {
            out.ops.push_back({.kind = op::reject, .first = 0, .second = 0});
        } else if (node.id() == 1) {
            out.ops.push_back({.kind = op::to, .first = sink, .second = 1});
        } else if (bdd_is_terminal(node) != 0) {
            const auto term = static_cast<std::size_t>(bdd_get_terminal(node));
            out.ops.push_back(
                {.kind = op::to, .first = term / 2, .second = term & 1U});
        } else {
            out.ops.push_back({.kind = op::test,
                               .first = index[bdd_low(node).id()],
                               .second = index[bdd_high(node).id()]});
        }
    }
    for (const bdd& state : aut->states) {
        out.root.push_back(index[state.id()]);
    }
    for (const int var : vars) {
        const auto slot = static_cast<std::size_t>(var);
        if (var < 0 || slot >= dict->bdd_map.size() ||
            dict->bdd_map[slot].type != spot::bdd_dict::var) {
            throw std::runtime_error("BDD variable " + std::to_string(var) +
                                     " is not an atom");
        }
        out.atoms.push_back(dict->bdd_map[slot].f.ap_name());
    }
    std::ranges::sort(out.atoms);
    return out;
}

// One step: the traces in each state at vec spread through its BDD to nxt,
// and those that reach an accepting terminal add to accepted.
void advance(const flat& aut, numbers& vec, numbers& nxt, numbers& weight,
             numbers& accepted) {
    const unsigned width = vec.width;
    const auto atoms = static_cast<unsigned>(aut.atoms.size());
    const std::size_t states = aut.root.size();
    const limb* in_sink = vec.at(states);
    if (!is_zero(in_sink, width)) {
        add_shifted(nxt.at(states), in_sink, atoms, width);
        add_shifted(accepted.at(0), in_sink, atoms, width);
    }
    for (std::size_t state = 0; state < states; ++state) {
        if (!is_zero(vec.at(state), width)) {
            add_shifted(weight.at(aut.root[state]), vec.at(state), atoms,
                        width);
        }
    }
    for (std::size_t i = 0; i < aut.ops.size(); ++i) {
        const limb* here = weight.at(i);
        if (is_zero(here, width)) {
            continue;
        }
        const op& node = aut.ops[i];
        if (node.kind == op::test) {
            if ((here[0] & 1U) != 0) {
                throw std::logic_error("a path tests more than n atoms");
            }
            add_half(weight.at(node.first), here, width);
            add_half(weight.at(node.second), here, width);
        } else if (node.kind == op::to) {
            add(nxt.at(node.first == sink ? states : node.first), here, width);
            if (node.second != 0) {
                add(accepted.at(0), here, width);
            }
        }
    }
}

// The number of accepted traces of length k: the weight that reaches an
// accepting terminal at step k.
std::string count(const flat& aut, int length) {
    if (length < 1) {
        return "0";
    }
    const auto atoms = static_cast<unsigned>(aut.atoms.size());
    const unsigned width =
        (((atoms * static_cast<unsigned>(length)) + 64) / 64) + 1;
    const std::size_t states = aut.root.size();  // vec[states] is the sink
    numbers vec(states + 1, width);
    numbers nxt(states + 1, width);
    numbers weight(aut.ops.size(), width);
    numbers accepted(1, width);
    vec.at(0)[0] = 1;
    for (int step = 1; step <= length; ++step) {
        weight.clear();
        nxt.clear();
        accepted.clear();
        advance(aut, vec, nxt, weight, accepted);
        std::swap(vec, nxt);
    }
    return decimal(accepted.at(0), width);
}

// The count's JSON line: the atoms the automaton tests and its count.
std::string answer(const flat& aut, int length) {
    std::ostringstream out;
    out << "{\"atoms\": [";
    for (std::size_t i = 0; i < aut.atoms.size(); ++i) {
        out << (i != 0 ? ", " : "") << json_str(aut.atoms[i]);
    }
    out << R"(], "count": ")" << count(aut, length) << "\"}\n";
    return out.str();
}

std::string error_json(const std::string& message) {
    return "{\"error\": " + json_str(message) + "}\n";
}

int run(const std::string& text, int length) {
    spot::parsed_formula parsed = spot::parse_infix_psl(text);
    if (!parsed.errors.empty() || !parsed.f) {
        parsed.format_errors(std::cerr);
        return 1;
    }
    const spot::bdd_dict_ptr dict = spot::make_bdd_dict();
    // The automaton is freed once flattened; only the ops remain.
    std::cout << answer(flatten(translate(parsed.f, dict), dict), length);
    return 0;
}

// The automata --serve has translated, least recently used first out once
// their BDD nodes pass the limit. The newest is always kept, however large.
class automaton_cache {
   public:
    explicit automaton_cache(std::size_t limit) : limit_(limit) {}

    spot::mtdfa_ptr find(const std::string& key) {
        const auto found = index_.find(key);
        if (found == index_.end()) {
            return nullptr;
        }
        order_.splice(order_.begin(), order_, found->second);
        return found->second->aut;
    }

    void insert(const std::string& key, spot::mtdfa_ptr aut, std::size_t size) {
        if (index_.contains(key)) {
            return;
        }
        order_.push_front({.key = key, .aut = std::move(aut), .size = size});
        index_.emplace(key, order_.begin());
        total_ += size;
        while (total_ > limit_ && order_.size() > 1) {
            total_ -= order_.back().size;
            index_.erase(order_.back().key);
            order_.pop_back();
        }
    }

   private:
    struct entry {
        std::string key;
        spot::mtdfa_ptr aut;
        std::size_t size = 0;  // BDD nodes
    };
    std::list<entry> order_;
    std::unordered_map<std::string, std::list<entry>::iterator> index_;
    std::size_t limit_;
    std::size_t total_ = 0;
};

// One JSON string from text at pos, which is at its opening quote; pos ends
// after the closing quote. It reads every escape json.dumps writes; a \u
// escape must name a code point outside the surrogates.
std::string json_string(std::string_view text, std::size_t& pos) {
    std::string out;
    ++pos;
    while (pos < text.size() && text[pos] != '"') {
        char chr = text[pos++];
        if (chr != '\\') {
            out.push_back(chr);
            continue;
        }
        if (pos >= text.size()) {
            break;
        }
        chr = text[pos++];
        if (chr == 'u') {
            unsigned code = 0;
            const auto [end, err] = std::from_chars(
                text.data() + pos, text.data() + std::min(pos + 4, text.size()),
                code, 16);
            if (err != std::errc() || end != text.data() + pos + 4 ||
                (code >= 0xD800 && code < 0xE000)) {
                throw std::invalid_argument("bad \\u escape in request");
            }
            pos += 4;
            if (code < 0x80) {
                out.push_back(static_cast<char>(code));
            } else if (code < 0x800) {
                out.push_back(static_cast<char>(0xC0U | (code >> 6U)));
                out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
            } else {
                out.push_back(static_cast<char>(0xE0U | (code >> 12U)));
                out.push_back(
                    static_cast<char>(0x80U | ((code >> 6U) & 0x3FU)));
                out.push_back(static_cast<char>(0x80U | (code & 0x3FU)));
            }
            continue;
        }
        constexpr std::string_view from = "\"\\/bfnrt";
        constexpr std::string_view into = "\"\\/\b\f\n\r\t";
        const std::size_t which = from.find(chr);
        if (which == std::string_view::npos) {
            throw std::invalid_argument("bad escape in request");
        }
        out.push_back(into[which]);
    }
    if (pos >= text.size()) {
        throw std::invalid_argument("unterminated string in request");
    }
    ++pos;
    return out;
}

// A request line: a JSON array of strings.
std::vector<std::string> parse_request(std::string_view line) {
    std::vector<std::string> out;
    std::size_t pos = 0;
    const auto skip = [&] {
        while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t')) {
            ++pos;
        }
    };
    // Skips past chr and the blanks after it.
    const auto expect = [&](char chr) {
        if (pos >= line.size() || line[pos] != chr) {
            throw std::invalid_argument("a request is a JSON array of strings");
        }
        ++pos;
        skip();
    };
    skip();
    expect('[');
    while (pos < line.size() && line[pos] == '"') {
        out.push_back(json_string(line, pos));
        skip();
        if (pos < line.size() && line[pos] == ',') {
            ++pos;
            skip();
        }
    }
    expect(']');
    if (pos != line.size()) {
        throw std::invalid_argument("trailing input after a request");
    }
    return out;
}

// The requests of --serve, over one BDD dictionary.
class server {
   public:
    server(int length, std::size_t cache_nodes)
        : length_(length), cache_(cache_nodes) {}

    std::string handle(const std::vector<std::string>& request) {
        if (request.size() == 2 && request[0] == "count") {
            return count_one(request[1]);
        }
        if (request.size() == 3 && request[0] == "and") {
            return count_and(request[1], request[2]);
        }
        return error_json(R"(a request is ["count", F] or ["and", F, G])");
    }

   private:
    // F's count, its automaton translated or found in the cache.
    std::string count_one(const std::string& text) {
        spot::mtdfa_ptr aut = cache_.find(text);
        if (aut) {
            return answer(flatten(aut, dict_), length_);
        }
        spot::parsed_formula parsed = spot::parse_infix_psl(text);
        if (!parsed.errors.empty() || !parsed.f) {
            std::ostringstream errors;
            parsed.format_errors(errors);
            return error_json(errors.str());
        }
        aut = translate(parsed.f, dict_);
        const flat flat_aut = flatten(aut, dict_);
        cache_.insert(text, std::move(aut), flat_aut.ops.size());
        return answer(flat_aut, length_);
    }

    // The count of (F) & (G) on the product of F's and G's cached automata.
    // The product is not minimised; its count over the atoms it tests is
    // the minimal automaton's, scaled to the atoms that one tests.
    std::string count_and(const std::string& left, const std::string& right) {
        const spot::mtdfa_ptr lhs = cache_.find(left);
        const spot::mtdfa_ptr rhs = cache_.find(right);
        if (!lhs || !rhs) {
            std::string missing = lhs ? "" : json_str(left);
            if (!rhs) {
                missing += (missing.empty() ? "" : ", ") + json_str(right);
            }
            return "{\"missing\": [" + missing + "]}\n";
        }
        return answer(flatten(spot::product(lhs, rhs), dict_), length_);
    }

    int length_;
    spot::bdd_dict_ptr dict_ = spot::make_bdd_dict();
    automaton_cache cache_;
};

// --serve: one request a line on stdin, one JSON answer a line on stdout.
int serve(int length, std::size_t cache_nodes) {
    server srv(length, cache_nodes);
    std::string line;
    while (std::getline(std::cin, line)) {
        std::string reply;
        try {
            reply = srv.handle(parse_request(line));
        } catch (const std::exception& e) {
            reply = error_json(e.what());
        }
        std::cout << reply << std::flush;
    }
    return 0;
}

// A non-negative integer option's value, or -1 when it is not one.
std::int64_t parse_count(std::string_view text) {
    std::int64_t value = -1;
    const auto [end, err] =
        std::from_chars(text.data(), text.data() + text.size(), value);
    if (err != std::errc() || end != text.data() + text.size() || value < 0) {
        return -1;
    }
    return value;
}

constexpr std::string_view usage =
    "usage: mtcount [-k K] FORMULA\n"
    "       mtcount [-k K] --serve [--cache-nodes N]\n";
}  // namespace

int main(int argc, char** argv) {
    const std::vector<std::string_view> args(argv + 1, argv + argc);
    std::int64_t length = 20;
    std::int64_t cache_nodes = 10'000'000;
    bool serving = false;
    std::vector<std::string_view> formulas;
    for (std::size_t i = 0; i < args.size(); ++i) {
        if (args[i] == "-k" && i + 1 < args.size()) {
            length = parse_count(args[++i]);
        } else if (args[i] == "--cache-nodes" && i + 1 < args.size()) {
            cache_nodes = parse_count(args[++i]);
        } else if (args[i] == "--serve") {
            serving = true;
        } else {
            formulas.push_back(args[i]);
        }
    }
    if (formulas.size() != (serving ? 0U : 1U) || length < 0 ||
        length > std::numeric_limits<int>::max() || cache_nodes < 0) {
        std::cerr << usage;
        return 2;
    }
    try {
        if (serving) {
            return serve(static_cast<int>(length),
                         static_cast<std::size_t>(cache_nodes));
        }
        return run(std::string(formulas[0]), static_cast<int>(length));
    } catch (const std::exception& e) {
        std::cerr << "mtcount: " << e.what() << '\n';
        return 1;
    }
}
