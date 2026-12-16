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
#include <spot/tl/parse.hh>
#include <spot/twa/bdddict.hh>
#include <spot/twaalgos/ltlf2dfa.hh>
#include <bddx.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iostream>
#include <set>
#include <stdexcept>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace
{
  using limb = std::uint64_t;

  // Fixed-width unsigned integers of `width` limbs, stored side by side in
  // one vector. Counting needs only addition and shifts: a state's v traces
  // enter its BDD as v << n, each test halves, and every path tests at most
  // n atoms, so no value exceeds 2^(n*k) and no halving drops a bit.
  struct numbers
  {
    unsigned width;
    std::vector<limb> data;

    numbers(std::size_t count, unsigned width)
      : width(width), data(count * width, 0)
    {
    }
    limb* at(std::size_t i) { return data.data() + i * width; }
    void clear() { std::fill(data.begin(), data.end(), 0); }
  };

  bool is_zero(const limb* x, unsigned w)
  {
    for (unsigned i = 0; i < w; ++i)
      if (x[i])
        return false;
    return true;
  }

  void add(limb* dst, const limb* src, unsigned w)
  {
    limb carry = 0;
    for (unsigned i = 0; i < w; ++i)
      {
        limb s = dst[i] + carry;
        carry = s < carry;
        dst[i] = s + src[i];
        carry += dst[i] < s;
      }
    if (carry)
      throw std::overflow_error("count overflows its width");
  }

  // dst += src >> 1
  void add_half(limb* dst, const limb* src, unsigned w)
  {
    limb carry = 0;
    for (unsigned i = 0; i < w; ++i)
      {
        limb half = (src[i] >> 1) | (i + 1 < w ? src[i + 1] << 63 : 0);
        limb s = dst[i] + carry;
        carry = s < carry;
        dst[i] = s + half;
        carry += dst[i] < s;
      }
    if (carry)
      throw std::overflow_error("count overflows its width");
  }

  // dst += src << n
  void add_shifted(limb* dst, const limb* src, unsigned n, unsigned w)
  {
    std::vector<limb> t(w, 0);
    unsigned q = n / 64, r = n % 64;
    for (unsigned i = 0; i + q < w; ++i)
      {
        t[i + q] |= src[i] << r;
        if (r && i + q + 1 < w)
          t[i + q + 1] |= src[i] >> (64 - r);
      }
    add(dst, t.data(), w);
  }

  std::string decimal(const limb* x, unsigned w)
  {
    std::vector<limb> v(x, x + w);
    std::string digits;
    while (!is_zero(v.data(), w))
      {
        unsigned __int128 rem = 0;
        for (unsigned i = w; i-- > 0;)
          {
            unsigned __int128 cur = (rem << 64) | v[i];
            v[i] = static_cast<limb>(cur / 10);
            rem = cur % 10;
          }
        digits.push_back(static_cast<char>('0' + static_cast<int>(rem)));
      }
    if (digits.empty())
      digits = "0";
    std::reverse(digits.begin(), digits.end());
    return digits;
  }

  std::string json_str(const std::string& s)
  {
    std::ostringstream o;
    o << '"';
    for (char ch: s)
      switch (const auto c = static_cast<unsigned char>(ch); c)
        {
        case '"': o << "\\\""; break;
        case '\\': o << "\\\\"; break;
        default:
          if (c < 0x20)
            {
              char buf[8];
              std::snprintf(buf, sizeof buf, "\\u%04x", c);
              o << buf;
            }
          else
            o << ch;
        }
    o << '"';
    return o.str();
  }

  // bin/ltlf2dfa.cc's translation with its default options.
  spot::mtdfa_ptr translate(spot::formula f, const spot::bdd_dict_ptr& dict)
  {
    if (f.is_quantified())
      {
        auto a = spot::ltlf_to_mtdfa(f, dict, true, true, true, false);
        a->names.clear();
        return spot::minimize_mtdfa(a);
      }
    return spot::ltlf_to_mtdfa_compose(f, dict, /*minimize*/ true,
                                       /*order_for_aps*/ false,
                                       /*want_names*/ false);
  }

  // One node of the automaton's BDDs, parents before children.
  struct op
  {
    enum kind_t { test, to, reject } kind;
    std::size_t a, b;  // test: low and high children; to: destination, accepting
  };
  // The state after bddtrue, where every trace accepts.
  constexpr std::size_t sink = static_cast<std::size_t>(-1);

  int run(const std::string& text, int k)
  {
    spot::parsed_formula pf = spot::parse_infix_psl(text);
    if (!pf.errors.empty() || !pf.f)
      {
        pf.format_errors(std::cerr);
        return 1;
      }
    spot::bdd_dict_ptr dict = spot::make_bdd_dict();
    std::vector<std::string> atoms;
    std::vector<op> ops;
    std::vector<std::size_t> root;
    {
      spot::mtdfa_ptr a = translate(pf.f, dict);
      std::unordered_map<int, std::size_t> index;
      std::vector<bdd> inner, leaves;
      std::vector<bdd> stack(a->states.begin(), a->states.end());
      std::set<int> vars;
      std::unordered_map<int, bool> seen;
      while (!stack.empty())
        {
          bdd b = stack.back();
          stack.pop_back();
          if (!seen.emplace(b.id(), true).second)
            continue;
          if (b.id() <= 1 || bdd_is_terminal(b))
            leaves.push_back(b);
          else
            {
              inner.push_back(b);
              vars.insert(bdd_var(b));
              stack.push_back(bdd_low(b));
              stack.push_back(bdd_high(b));
            }
        }
      // A BDD tests its variables in level order, so sorting by level puts
      // every parent before its children.
      std::stable_sort(inner.begin(), inner.end(),
                       [](bdd x, bdd y) { return bdd_level(x) < bdd_level(y); });
      std::vector<bdd> order = inner;
      order.insert(order.end(), leaves.begin(), leaves.end());
      for (std::size_t i = 0; i < order.size(); ++i)
        index[order[i].id()] = i;
      ops.reserve(order.size());
      for (bdd b: order)
        if (b.id() == 0)
          ops.push_back({op::reject, 0, 0});
        else if (b.id() == 1)
          ops.push_back({op::to, sink, 1});
        else if (bdd_is_terminal(b))
          {
            auto t = static_cast<std::size_t>(bdd_get_terminal(b));
            ops.push_back({op::to, t / 2, t & 1});
          }
        else
          ops.push_back({op::test, index[bdd_low(b).id()],
                         index[bdd_high(b).id()]});
      for (const bdd& s: a->states)
        root.push_back(index[s.id()]);
      for (int v: vars)
        {
          auto var = static_cast<std::size_t>(v);
          if (v < 0 || var >= dict->bdd_map.size()
              || dict->bdd_map[var].type != spot::bdd_dict::var)
            {
              std::cerr << "mtcount: BDD variable " << v
                        << " is not an atom\n";
              return 1;
            }
          atoms.push_back(dict->bdd_map[var].f.ap_name());
        }
    }  // the automaton is freed here; only ops remain

    std::sort(atoms.begin(), atoms.end());
    auto n = static_cast<unsigned>(atoms.size());
    unsigned width = (n * static_cast<unsigned>(std::max(k, 1)) + 64) / 64 + 1;
    std::size_t states = root.size();  // vec[states] holds the sink
    numbers vec(states + 1, width), nxt(states + 1, width),
      weight(ops.size(), width);
    numbers accepted(1, width);
    if (k >= 1)
      vec.at(0)[0] = 1;
    for (int step = 1; step <= k; ++step)
      {
        weight.clear();
        nxt.clear();
        accepted.clear();
        const limb* in_sink = vec.at(states);
        if (!is_zero(in_sink, width))
          {
            add_shifted(nxt.at(states), in_sink, n, width);
            add_shifted(accepted.at(0), in_sink, n, width);
          }
        for (std::size_t s = 0; s < states; ++s)
          if (!is_zero(vec.at(s), width))
            add_shifted(weight.at(root[s]), vec.at(s), n, width);
        for (std::size_t i = 0; i < ops.size(); ++i)
          {
            limb* w = weight.at(i);
            if (is_zero(w, width))
              continue;
            const op& o = ops[i];
            if (o.kind == op::test)
              {
                if (w[0] & 1)
                  throw std::logic_error("a path tests more than n atoms");
                add_half(weight.at(o.a), w, width);
                add_half(weight.at(o.b), w, width);
              }
            else if (o.kind == op::to)
              {
                add(nxt.at(o.a == sink ? states : o.a), w, width);
                if (o.b)
                  add(accepted.at(0), w, width);
              }
          }
        std::swap(vec, nxt);
      }

    std::cout << "{\"atoms\": [";
    for (unsigned i = 0; i < n; ++i)
      std::cout << (i ? ", " : "") << json_str(atoms[i]);
    std::cout << "], \"count\": \""
              << (k >= 1 ? decimal(accepted.at(0), width) : "0") << "\"}\n";
    return 0;
  }
}

int main(int argc, char** argv)
{
  int k = 20;
  const char* formula = nullptr;
  for (int i = 1; i < argc; ++i)
    if (!std::strcmp(argv[i], "-k") && i + 1 < argc)
      k = std::atoi(argv[++i]);
    else if (!formula)
      formula = argv[i];
    else
      formula = nullptr, i = argc;
  if (!formula || k < 0)
    {
      std::cerr << "usage: mtcount [-k K] FORMULA\n";
      return 2;
    }
  try
    {
      return run(formula, k);
    }
  catch (const std::exception& e)
    {
      std::cerr << "mtcount: " << e.what() << '\n';
      return 1;
    }
}
