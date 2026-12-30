#include "Equation.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <utility>

#define exprtk_disable_string_capabilities
#define exprtk_disable_rtl_io
#define exprtk_disable_enhanced_features
#include "exprtk.hpp"

static constexpr int kMaxSignals = 16;
static constexpr double kLimit = 1e6;

static const char* const kFunctions[] = {
  "sin", "cos", "tan", "asin", "acos", "atan", "atan2", "sinh", "cosh", "tanh", "exp", "log", "log2", "log10", "sqrt", "pow",
  "abs", "sgn", "floor", "ceil", "round", "trunc", "frac", "min", "max", "clamp", "if"
};

template <typename List, typename T>
static bool Contains(const List& list, const T& item) { return std::find(std::begin(list), std::end(list), item) != std::end(list); }

static bool IsKnob(const std::string& word) { return word.size() == 1 && word[0] >= 'a' && word[0] < 'a' + Equation::kKnobs; }
static bool IsReserved(const std::string& word)
{
  return IsKnob(word) || Contains(kFunctions, word) || word == "n" || word == "sr" || word == "pi" || word == "e" || word == "and" || word == "or";
}

struct Word
{
  std::string text;
  Token::EType type;
  size_t pos;
  bool IsName() const { return isalpha((unsigned char) text[0]); }
};

/** One "name[n] = ..." */
struct Statement
{
  std::string name = "y";
  bool named = false;      // or just "...", which is short for "y[n] = ..."
  std::vector<Word> words; // the right side
  size_t pos = 0;
};

/** Splits text at each ";", and each part at its "=" */
static std::vector<Statement> Split(const std::string& text)
{
  std::vector<Statement> statements;
  std::vector<Word> words;

  auto finish = [&]() {
    if (words.empty()) return;
    Statement s;
    s.pos = words[0].pos;
    if (words.size() > 4 && words[0].IsName() && words[1].text == "[" && words[2].text == "n" && words[3].text == "]"
        && words[4].text == "=" && (words.size() == 5 || words[5].text != "="))
    {
      s.name = words[0].text;
      s.named = true;
      words.erase(words.begin(), words.begin() + 5);
    }
    s.words = std::exchange(words, {});
    statements.push_back(s);
  };

  for (const auto& token : Equation::Tokenize(text))
  {
    const auto word = text.substr(token.pos, token.len);
    if (word == ";") finish();
    else if (word != " ") words.push_back({word, token.type, token.pos});
  }
  finish();
  return statements;
}

/** @param c coefficients from the constant up. The first and last must not be 0 */
static Equation::Roots FindRoots(const std::vector<double>& c)
{
  using Complex = std::complex<double>;
  const int n = (int) c.size() - 1;
  Equation::Roots roots;

  // Start on circles with about the right radii: the slopes of the upper convex hull of log|c|
  std::vector<int> hull;
  auto slope = [&](int i, int j) { return (std::log(std::fabs(c[j])) - std::log(std::fabs(c[i]))) / (j - i); };
  for (int i = 0; i <= n; i++)
  {
    if (c[i] == 0.) continue;
    while (hull.size() > 1 && slope(hull[hull.size() - 2], hull.back()) <= slope(hull.back(), i)) hull.pop_back();
    hull.push_back(i);
  }
  for (size_t h = 1; h < hull.size(); h++)
    for (int i = hull[h - 1], count = hull[h] - i, k = 0; k < count; k++)
      roots.push_back(std::polar(std::exp(-slope(i, hull[h])), 6.283185307179586 * k / count + .7 + h));

  // Aberth's method: Newton's, with roots that repel each other
  for (int iteration = 0; iteration < 200; iteration++)
  {
    double change = 0.;
    for (int i = 0; i < n; i++)
    {
      // Outside of the unit circle, evaluate the reversed polynomial at 1/z to stay in range
      const Complex z = roots[i];
      const bool outside = std::abs(z) > 1.;
      const Complex u = outside ? 1. / z : z;
      Complex p = 0., slopeP = 0.;
      for (int k = n; k >= 0; k--)
      {
        slopeP = slopeP * u + p;
        p = p * u + c[outside ? n - k : k];
      }
      if (p == 0.) continue;
      Complex step = slopeP / p; // p'/p
      if (outside) step = u * ((double) n - u * step);
      for (int k = 0; k < n; k++)
        if (k != i && roots[k] != z) step -= 1. / (z - roots[k]);
      if (step == 0.) continue;
      step = 1. / step;
      roots[i] -= step;
      change = std::max(change, std::abs(step) / std::max(std::abs(z), 1e-12));
    }
    if (change < 1e-14) break;
  }
  return roots;
}

struct Equation::Program
{
  struct History // a signal's past on one channel. Everything before start is 0
  {
    std::vector<double> buffer;
    int64_t start = 0;
    std::atomic<double> last {0.};

    double At(int64_t i) const { return i < start ? 0. : buffer[i & (buffer.size() - 1)]; }
    void Set(int64_t i, double v) { buffer[i & (buffer.size() - 1)] = v; }
  };

  struct Reference // one "x[...]" in the text
  {
    size_t signal, pos, expression;
    double minDelay; // 0 if the signal's newest sample is known by then, otherwise 1
    bool self;
    int nReads = 0, nEarly = 0, nFuture = 0, nLate = 0;
    double probe = 0., delay = 0.; // while finding the transfer function: the value to read, and where it was read
  };

  struct Reader : exprtk::ifunction<double>
  {
    Reader(Program& owner) : exprtk::ifunction<double>(2), p(owner) {}
    double operator()(const double& reference, const double& index) override { return p.Read(p.mReferences[(size_t) reference], index); }
    Program& p;
  };

  explicit Program(double sampleRate) : mSR(sampleRate) {}

  double Read(Reference& ref, double index)
  {
    const double delay = mN - index;
    if (mChecking)
    {
      ref.nReads++;
      ref.nEarly += delay < ref.minDelay - 1e-6;
      ref.nFuture += delay < -1e-6;
      ref.nLate += delay > kMaxSeconds * mSR;
    }
    if (!(delay <= kMaxSeconds * mSR)) return 0.;
    index = std::min(index, mN - ref.minDelay);
    if (mProbing)
    {
      ref.delay = mN - index;
      return ref.probe;
    }

    // Between two samples, draw a line
    const auto& history = mSignals[ref.signal][mCh];
    const double whole = std::floor(index), frac = index - whole;
    const double v = history.At((int64_t) whole);
    return frac ? v + (history.At((int64_t) whole + 1) - v) * frac : v;
  }

  bool Parse(const std::string& text, Error& error)
  {
    auto fail = [&](size_t pos, const std::string& message) { error = {pos, message}; return false; };

    const auto statements = Split(text);
    if (statements.empty()) return fail(0, "Type an equation, like y[n] = x[n] - 0.5x[n-2]");
    if (statements.size() >= kMaxSignals) return fail(statements[kMaxSignals - 1].pos, "Too many equations");

    std::map<std::string, size_t> signals {{"x", 0}};
    for (const auto& s : statements)
    {
      if (s.name == "x") return fail(s.pos, "x[n] is the input, it can't be changed");
      if (IsReserved(s.name)) return fail(s.pos, s.name + " is taken, pick another name");
      if (s.words.empty()) return fail(text.size(), s.name + "[n] equals what?");
      if (!s.named && s.words.size() == 4 && s.words[0].text == "y" && s.words[2].text == "n") return fail(text.size(), "y[n] equals what?"); // still typing
      if (!s.named)
        for (size_t i = 0; i < s.words.size(); i++)
          if (s.words[i].text == "=" && !IsComparison(s.words, i)) return fail(s.pos, "Start with y[n] = and move everything else to the right");
      if (!signals.emplace(s.name, signals.size()).second) return fail(s.pos, s.name + "[n] is already defined");
    }
    if (!signals.count("y")) return fail(text.size(), "Define the output: y[n] = ...");

    exprtk::symbol_table<double> symbols;
    for (int i = 0; i < kKnobs; i++) symbols.add_variable(std::string(1, (char) ('a' + i)), mKnobs[i]);
    symbols.add_variable("n", mN);
    symbols.add_constant("sr", mSR);
    symbols.add_constant("e", std::exp(1.));
    symbols.add_pi();
    symbols.add_function("read", mReader);

    for (const auto& s : statements)
    {
      std::string code;
      std::vector<size_t> origin; // position in code -> position in text
      if (!Translate(s, signals, code, origin, error)) return false;

      exprtk::parser<double> parser;
      exprtk::expression<double> expression;
      expression.register_symbol_table(symbols);
      if (!parser.compile(code, expression))
      {
        const size_t pos = parser.error_count() ? parser.get_error(0).token.position : code.size();
        return fail(pos < origin.size() ? origin[pos] : s.words.back().pos + s.words.back().text.size(), "Something is missing or misplaced here");
      }
      mExpressions.push_back(expression);
      mTargets.push_back(signals[s.name]);
    }
    mOutput = signals["y"];

    size_t size = 1;
    while (size < kMaxSeconds * mSR + 2.) size *= 2;
    mSignals = std::vector<std::array<History, 2>>(signals.size());
    for (auto& signal : mSignals)
      for (auto& history : signal) history.buffer.resize(size);

    return CheckIndices(error);
  }

  static bool IsComparison(const std::vector<Word>& words, size_t i) // "==" "!=" "<=" ">="
  {
    auto adjacent = [&](size_t left) { return words[left + 1].pos == words[left].pos + 1; };
    return (i && adjacent(i - 1) && std::strchr("=!<>", words[i - 1].text[0])) || (i + 1 < words.size() && adjacent(i) && words[i + 1].text == "=");
  }

  /** Turns "0.5x[n-2]" into "0.5*read(0,n-2)" */
  bool Translate(const Statement& s, const std::map<std::string, size_t>& signals, std::string& code, std::vector<size_t>& origin, Error& error)
  {
    auto fail = [&](size_t pos, const std::string& message) { error = {pos, message}; return false; };
    const auto& words = s.words;
    std::vector<const Word*> open;
    int nIndices = 0;
    bool afterValue = false;

    for (size_t i = 0; i < words.size(); i++)
    {
      const auto& word = words[i];
      const std::string next = i + 1 < words.size() ? words[i + 1].text : "";
      const char c = word.text[0];
      const bool isNumber = word.type == Token::kNumber && !word.IsName(), isOperator = word.text == "and" || word.text == "or";
      std::string out = word.text;

      if (afterValue && isNumber) return fail(word.pos, "An operator is missing before " + word.text);
      if (afterValue && (c == '(' || (word.IsName() && !isOperator))) out = "*" + out;

      if (word.IsName() && !isOperator)
      {
        const auto signal = signals.find(word.text);
        const bool isFunction = Contains(kFunctions, word.text);

        if (next == "[")
        {
          if (IsKnob(word.text)) return fail(word.pos, word.text + " is a knob, it has no [n]");
          if (IsReserved(word.text)) return fail(word.pos, word.text + " is not a signal, it has no [n]");
          if (signal == signals.end()) return fail(word.pos, word.text + "[n] is not defined");
          const bool known = signal->second < mTargets.size() + 1; // the input, or computed earlier
          out = (afterValue ? "*read(" : "read(") + std::to_string(mReferences.size()) + ",";
          mReferences.push_back({signal->second, word.pos, mTargets.size(), known ? 0. : 1., word.text == s.name});
          open.push_back(&words[++i]);
          nIndices++;
          afterValue = false;
        }
        else if (isFunction)
        {
          if (next != "(") return fail(word.pos, word.text + " needs parentheses, like " + word.text + "(x[n])");
          afterValue = false;
          code += out;
          origin.resize(code.size(), word.pos);
          code += "(";
          origin.resize(code.size(), word.pos);
          open.push_back(&words[++i]);
          continue;
        }
        else
        {
          if (word.text == "x" || signal != signals.end()) return fail(word.pos, "Which sample of " + word.text + "? Write " + word.text + "[n]");
          if (!IsReserved(word.text)) return fail(word.pos, word.text + " is unknown");
          if (IsKnob(word.text)) mUses[c - 'a'] = true;
          mAnimated |= word.text == "n" && !nIndices;
          afterValue = true;
        }
      }
      else if (isNumber) afterValue = true;
      else if (c == '(')
      {
        open.push_back(&word);
        afterValue = false;
      }
      else if (c == '[') return fail(word.pos, "Only signals have an index, like x[n-1]");
      else if (c == ')' || c == ']')
      {
        if (open.empty() || open.back()->text != (c == ')' ? "(" : "[")) return fail(word.pos, std::string("This ") + c + " doesn't match");
        nIndices -= c == ']';
        open.pop_back();
        out = ")";
        afterValue = true;
      }
      else
      {
        if (c == '=' && !IsComparison(words, i)) return fail(word.pos, "Only one = per equation. Separate equations with ;  Compare with ==");
        if (!isOperator && !std::strchr("+-*/^%,<>=!&|", c)) return fail(word.pos, "Unexpected " + word.text);
        if (isOperator) out = " " + out + " ";
        afterValue = false;
      }
      code += out;
      origin.resize(code.size(), word.pos);
    }

    if (!open.empty()) return fail(open.back()->pos, open.back()->text == "[" ? "This [ needs a ]" : "This ( needs a )");
    mAnimated |= s.name != "y"; // intermediate signals might be oscillators
    return true;
  }

  /** Finds indices that make no sense at any knob position. The others are limited while playing */
  bool CheckIndices(Error& error)
  {
    mChecking = true;
    for (double knob : {0., .5, 1.})
      for (int n = 1000; n < 1008; n++)
      {
        mKnobs.fill(knob);
        mN = n;
        for (auto& expression : mExpressions) expression.value();
      }
    mChecking = false;
    mN = 0.;

    for (const auto& ref : mReferences)
    {
      if (!ref.nReads) continue;
      if (ref.nFuture == ref.nReads) error = {ref.pos, "This sample is in the future, only n and earlier are known"};
      else if (ref.nEarly == ref.nReads) error = {ref.pos, ref.self ? "This is what's being calculated, use an earlier sample like [n-1]" : "This is calculated later, define it first or use [n-1]"};
      else if (ref.nLate == ref.nReads) error = {ref.pos, "This is too long ago, the limit is " + std::to_string((int) (kMaxSeconds * mSR)) + " samples"};
      else continue;
      return false;
    }
    return true;
  }

  /** One "coefficient * signal[n - delay]" */
  struct Term { size_t signal; int delay; double coefficient; };

  /** Finds the terms of an expression by feeding it test values @return false if it isn't a constant sum of terms */
  bool FindTerms(size_t e, std::vector<Term>& terms)
  {
    std::vector<Reference*> refs;
    for (auto& ref : mReferences)
      if (ref.expression == e) refs.push_back(&ref);

    auto evaluate = [&](auto value) {
      for (size_t i = 0; i < refs.size(); i++) { refs[i]->probe = value(i); refs[i]->delay = -1.; }
      return mExpressions[e].value();
    };
    auto silence = [](size_t) { return 0.; };

    mN = 1000.;
    const double offset = evaluate(silence);
    std::vector<double> delays, gains;
    for (auto* ref : refs) delays.push_back(ref->delay);
    for (size_t i = 0; i < refs.size(); i++) gains.push_back(evaluate([=](size_t k) { return k == i ? 1. : 0.; }) - offset);

    // It must be the same sum for other values, and at other times
    for (double n : {1000., 1001., 1002., 1005., 1017., 54321.})
    {
      mN = n;
      const double offsetN = evaluate(silence);
      for (double level : {1e-3, 1., 1e4})
      {
        auto test = [=](size_t i) { return level * std::sin(1. + 2.4 * i + n); };
        const double out = evaluate(test);
        double sum = offsetN, size = 1e-3 * level + std::fabs(offsetN);
        for (size_t i = 0; i < refs.size(); i++)
        {
          if (!(std::fabs(refs[i]->delay - delays[i]) < 1e-6)) return false;
          sum += gains[i] * test(i);
          size += std::fabs(gains[i]) * level;
        }
        if (!(std::fabs(out - sum) <= 1e-9 * size)) return false;
      }
    }

    for (size_t i = 0; i < refs.size(); i++)
    {
      if (delays[i] < 0. || gains[i] == 0.) continue;
      const double whole = std::floor(delays[i] + 1e-6), frac = std::max(delays[i] - whole, 0.); // between two samples, it reads both
      terms.push_back({refs[i]->signal, (int) whole, gains[i] * (frac < 1e-6 ? 1. : 1. - frac)});
      if (frac >= 1e-6) terms.push_back({refs[i]->signal, (int) whole + 1, gains[i] * frac});
    }
    return true;
  }

  Transfer FindTransfer()
  {
    using Complex = std::complex<double>;

    // Only the signals that reach the output matter. Signal i is written by expression i - 1
    std::vector<size_t> used {mOutput};
    for (size_t i = 0; i < used.size(); i++)
      for (const auto& ref : mReferences)
        if (ref.expression == used[i] - 1 && ref.signal && !Contains(used, ref.signal)) used.push_back(ref.signal);

    const size_t size = used.size();
    std::vector<std::vector<Term>> rows(size);
    int maxOrder = 0;
    for (size_t r = 0; r < size; r++)
    {
      if (!FindTerms(used[r] - 1, rows[r])) return {Transfer::kNotLTI, {}, {}};
      int longest = 0;
      for (const auto& term : rows[r]) longest = std::max(longest, term.delay);
      maxOrder += longest;
    }
    if (maxOrder > kMaxOrder) return {Transfer::kTooLong, {}, {}};

    // The equations are linear in the signals, so Cramer's rule gives output/input as a ratio of determinants.
    // Both are polynomials in 1/z: evaluate them around the unit circle, and transform back to coefficients
    const int nPoints = maxOrder + 1;
    auto polynomial = [&](bool numerator) {
      std::vector<Complex> values(nPoints), circle(nPoints);
      for (int p = 0; p < nPoints; p++) circle[p] = std::polar(1., -6.283185307179586 * p / nPoints);
      for (int p = 0; p < nPoints; p++)
      {
        std::vector<std::vector<Complex>> m(size, std::vector<Complex>(size));
        for (size_t r = 0; r < size; r++)
        {
          if (!numerator || r) m[r][r] = 1.;
          for (const auto& term : rows[r])
          {
            const Complex v = term.coefficient * circle[(size_t) p * term.delay % nPoints];
            const size_t column = std::find(used.begin(), used.end(), term.signal) - used.begin(); // the output's is 0
            if (term.signal && !(numerator && column == 0)) m[r][column] -= v;
            if (!term.signal && numerator) m[r][0] += v; // the input replaces the output
          }
        }
        Complex det = 1.;
        for (size_t c = 0; c < size; c++)
        {
          size_t pivot = c;
          for (size_t r = c + 1; r < size; r++) if (std::abs(m[r][c]) > std::abs(m[pivot][c])) pivot = r;
          if (pivot != c) { std::swap(m[c], m[pivot]); det = -det; }
          det *= m[c][c];
          if (m[c][c] == 0.) break;
          for (size_t r = c + 1; r < size; r++)
          {
            const Complex f = m[r][c] / m[c][c];
            for (size_t k = c; k < size; k++) m[r][k] -= f * m[c][k];
          }
        }
        values[p] = det;
      }
      std::vector<double> c(nPoints);
      double largest = 0.;
      for (int k = 0; k < nPoints; k++)
      {
        Complex sum = 0.;
        for (int p = 0; p < nPoints; p++) sum += values[p] * std::conj(circle[(size_t) p * k % nPoints]);
        c[k] = sum.real() / nPoints;
        largest = std::max(largest, std::fabs(c[k]));
      }
      for (auto& v : c) if (std::fabs(v) <= 1e-13 * largest) v = 0.; // rounding errors
      while (!c.empty() && c.back() == 0.) c.pop_back();
      return c;
    };

    // c0 + c1/z + c2/z^2 -> c0 z^2 + c1 z + c2. A shorter polynomial gets roots at 0
    auto roots = [](const std::vector<double>& c, size_t order) {
      std::vector<double> reversed(c.rbegin(), c.rend());
      while (!reversed.empty() && reversed.back() == 0.) reversed.pop_back();
      auto list = reversed.empty() ? Roots() : FindRoots(reversed);
      if (!c.empty()) list.resize(list.size() + order - (c.size() - 1));
      return list;
    };
    const auto numerator = polynomial(true), denominator = polynomial(false);
    if (numerator.empty()) return {};
    const size_t order = std::max(numerator.size(), denominator.size()) - 1;
    return {Transfer::kValid, roots(numerator, order), roots(denominator, order)};
  }

  const double mSR;
  std::atomic<int64_t> mTime {0}, mOverflow {INT64_MIN / 2};
  double mN = 0.;
  int mCh = 0;
  Knobs mKnobs {};
  std::array<bool, kKnobs> mUses {};
  bool mAnimated = false, mChecking = false, mProbing = false;
  size_t mOutput = 0;
  std::vector<std::array<History, 2>> mSignals; // the input, then one per expression
  std::vector<Reference> mReferences;
  std::vector<size_t> mTargets;
  Reader mReader {*this};
  std::vector<exprtk::expression<double>> mExpressions;
};

std::vector<Token> Equation::Tokenize(const std::string& text)
{
  std::vector<Token> tokens;

  for (size_t i = 0; i < text.size();)
  {
    auto scan = [&](size_t from, auto pred) { while (from < text.size() && pred((unsigned char) text[from])) from++; return from; };
    auto digit = [](int k) { return isdigit(k) != 0; };
    const unsigned char c = text[i];
    Token token {Token::kOther, i, 1};

    if (isdigit(c) || c == '.')
    {
      size_t end = scan(i, [](int k) { return isdigit(k) || k == '.'; });
      if (end < text.size() && text[end] == 'e') // 1e-3, but not 2e^x
      {
        const size_t sign = end + 1 < text.size() && std::strchr("+-", text[end + 1]) ? 1 : 0;
        const size_t exponent = scan(end + 1 + sign, digit);
        if (exponent > end + 1 + sign) end = exponent;
      }
      token = {Token::kNumber, i, end - i};
    }
    else if (isalpha(c))
    {
      token.len = scan(i, [](int k) { return isalnum(k) || k == '_'; }) - i;
      const auto word = text.substr(i, token.len);
      const auto next = text.find_first_not_of(' ', i + token.len);

      if (IsKnob(word)) token.type = Token::kKnob;
      else if (Contains(kFunctions, word)) token.type = Token::kFunction;
      else if (word == "pi" || word == "e") token.type = Token::kNumber;
      else if (word == "n" || word == "sr" || (next != std::string::npos && text[next] == '[')) token.type = Token::kSignal;
    }
    tokens.push_back(token);
    i += token.len;
  }
  return tokens;
}

std::unique_ptr<Equation> Equation::Compile(const std::string& text, double sampleRate, Error* error)
{
  std::unique_ptr<Equation> eq(new Equation(sampleRate));
  Error e;
  const bool ok = eq->mProgram->Parse(text, e);
  if (error) *error = e;
  return ok ? std::move(eq) : nullptr;
}

std::string Equation::Chain(const std::string& first, const std::string& second)
{
  auto names = [](const std::string& text) {
    std::vector<std::string> list;
    for (const auto& s : Split(text)) list.push_back(s.name);
    return list;
  };
  auto rename = [](std::string text, const std::map<std::string, std::string>& to) {
    const auto tokens = Tokenize(text);
    for (auto token = tokens.rbegin(); token != tokens.rend(); ++token)
    {
      const auto found = to.find(text.substr(token->pos, token->len));
      if (found != to.end()) text.replace(token->pos, token->len, found->second);
    }
    return text;
  };

  std::vector<std::string> used = names(first);
  for (const auto& name : names(second)) used.push_back(name);
  auto fresh = [&]() {
    std::string name;
    for (char c : std::string("wvuszqr")) if (!Contains(used, name = std::string(1, c))) { used.push_back(name); return name; }
    for (int i = 1; Contains(used, name = "w" + std::to_string(i)); i++) {}
    used.push_back(name);
    return name;
  };

  auto text = first;
  for (const auto& s : Split(first))
    if (!s.named) text.insert(s.pos, "y[n] = ");
  while (!text.empty() && (text.back() == ' ' || text.back() == ';')) text.pop_back();

  const auto link = fresh(); // carries the first output to the second input
  std::map<std::string, std::string> to {{"x", link}};
  for (const auto& name : names(second))
    if (name != "y" && Contains(names(first), name)) to[name] = fresh();
  return rename(text, {{"y", link}}) + "; " + rename(second, to);
}

Equation::Equation(double sampleRate) : mProgram(std::make_unique<Program>(sampleRate)) {}
Equation::~Equation() = default;

double Equation::Process(int ch, double in, const Knobs& knobs)
{
  auto& p = *mProgram;
  const int64_t n = p.mTime.load(std::memory_order_relaxed);
  p.mCh = ch;
  p.mN = (double) n;
  p.mKnobs = knobs;
  p.mSignals[0][ch].Set(n, in);

  for (size_t i = 0; i < p.mExpressions.size(); i++)
  {
    double v = p.mExpressions[i].value();
    if (!(std::fabs(v) < kLimit)) // also catches NaN
    {
      p.mOverflow = n;
      if (!std::isfinite(v))
      {
        for (auto& signal : p.mSignals) signal[ch].start = n + 1; // it would spread through the feedback forever
        return 0.;
      }
      v = std::copysign(kLimit, v);
    }
    if (std::fabs(v) < 1e-30) v = 0.; // denormals are slow
    auto& history = p.mSignals[p.mTargets[i]][ch];
    history.Set(n, v);
    history.last.store(v, std::memory_order_relaxed);
  }
  return p.mSignals[p.mOutput][ch].last.load(std::memory_order_relaxed);
}

void Equation::Tick() { mProgram->mTime.store(mProgram->mTime.load(std::memory_order_relaxed) + 1, std::memory_order_relaxed); }

void Equation::SetTime(const Equation& other)
{
  const int64_t n = other.mProgram->mTime;
  mProgram->mTime = n;
  for (auto& signal : mProgram->mSignals)
    for (auto& history : signal) history.start = n;
}

void Equation::SyncTo(const Equation& other)
{
  SetTime(other);
  const int64_t n = mProgram->mTime;
  for (size_t i = 1; i < mProgram->mSignals.size(); i++)
  {
    if (i == mProgram->mOutput) continue;
    for (int ch = 0; ch < 2; ch++)
    {
      auto& history = mProgram->mSignals[i][ch];
      history.start = n - 1;
      history.Set(n - 1, other.mProgram->mSignals[i][ch].last);
    }
  }
}

Equation::Transfer Equation::FindTransfer(const Knobs& knobs)
{
  mProgram->mKnobs = knobs;
  mProgram->mProbing = true;
  auto transfer = mProgram->FindTransfer();
  mProgram->mProbing = false;
  return transfer;
}

double Equation::SampleRate() const { return mProgram->mSR; }
bool Equation::Uses(int knob) const { return mProgram->mUses[knob]; }
bool Equation::IsAnimated() const { return mProgram->mAnimated; }
bool Equation::IsOverflowing() const { return mProgram->mTime - mProgram->mOverflow < mProgram->mSR / 2.; }
