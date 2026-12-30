// Checks what the equations do to sine waves and impulses
#include "../Equation.h"
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

static constexpr double kSR = 48000., kTau = 6.283185307179586;
static int gFailures = 0;

static void Check(const char* name, bool ok, double value)
{
  printf("%s %-60s %g\n", ok ? "ok  " : "FAIL", name, value);
  gFailures += !ok;
}

static void Near(const char* name, double value, double target, double tolerance) { Check(name, std::fabs(value - target) < tolerance, value); }

template <typename Input>
static std::vector<double> Run(const std::string& text, int n, Input input, Equation::Knobs knobs = {})
{
  std::vector<double> out(n);
  if (auto eq = Equation::Compile(text, kSR))
    for (int s = 0; s < n; s++, eq->Tick()) out[s] = eq->Process(0, input(s), knobs);
  else
    Check(text.c_str(), false, 0.);
  return out;
}

static double Peak(const std::vector<double>& v, int from, int to)
{
  double peak = 0.;
  for (int i = from; i < to; i++) peak = std::max(peak, std::fabs(v[i]));
  return peak;
}

static double GainDb(const std::string& text, double hz, Equation::Knobs knobs = {})
{
  return 20. * std::log10(Peak(Run(text, 48000, [=](int s) { return 0.5 * std::sin(kTau * hz * s / kSR); }, knobs), 24000, 48000) / 0.5);
}

static void Values(const char* text, std::vector<double> expected, Equation::Knobs knobs = {}, bool ramp = false)
{
  const auto out = Run(text, (int) expected.size(), [=](int s) { return ramp ? s + 1. : s == 0 ? 1. : 0.; }, knobs);
  double error = 0.;
  for (size_t i = 0; i < out.size(); i++) error = std::max(error, std::fabs(out[i] - expected[i]));
  Check(text, error < 1e-9, error);
}

static void Rejects(const char* text, size_t pos, const char* message)
{
  Equation::Error error;
  const bool ok = !Equation::Compile(text, kSR, &error) && error.pos == pos && error.message.find(message) != std::string::npos;
  Check((std::string("rejects ") + text).c_str(), ok, (double) error.pos);
  if (!ok) printf("     %s\n", error.message.c_str());
}

/** Compares with expected roots, in any order */
static void PolesZeros(const char* text, Equation::Roots poles, Equation::Roots zeros, Equation::Knobs knobs = {})
{
  const auto h = Equation::Compile(text, kSR)->FindTransfer(knobs);
  double error = h.kind == Equation::Transfer::kValid && h.poles.size() == poles.size() && h.zeros.size() == zeros.size() ? 0. : 1.;
  auto compare = [&](Equation::Roots found, const Equation::Roots& expected) {
    for (const auto& root : expected)
    {
      auto near = std::min_element(found.begin(), found.end(), [&](auto a, auto b) { return std::abs(a - root) < std::abs(b - root); });
      if (near == found.end()) return;
      error = std::max(error, std::abs(*near - root));
      found.erase(near);
    }
  };
  compare(h.poles, poles);
  compare(h.zeros, zeros);
  Check((std::string("poles, zeros of ") + text).c_str(), error < 1e-6, error);
}

/** The distances to the roots must predict how the gain differs between frequencies */
static void PredictsGain(const char* text, Equation::Knobs knobs = {})
{
  const auto h = Equation::Compile(text, kSR)->FindTransfer(knobs);
  auto predict = [&](double hz) {
    double db = 0.;
    for (const auto& zero : h.zeros) db += 20. * std::log10(std::abs(std::polar(1., kTau * hz / kSR) - zero));
    for (const auto& pole : h.poles) db -= 20. * std::log10(std::abs(std::polar(1., kTau * hz / kSR) - pole));
    return db;
  };
  double error = h.poles.empty();
  for (double hz : {100., 3100., 9700.})
    error = std::max(error, std::fabs(predict(hz) - predict(1000.) - GainDb(text, hz, knobs) + GainDb(text, 1000., knobs)));
  Check((std::string("roots predict ") + text).c_str(), error < .05, error);
}

static void NoTransfer(const char* text, Equation::Transfer::EKind kind, Equation::Knobs knobs = {.5, .5, .5, .5})
{
  const auto h = Equation::Compile(text, kSR)->FindTransfer(knobs);
  Check((std::string("no poles, zeros for ") + text).c_str(), h.kind == kind && h.poles.empty() && h.zeros.empty(), h.kind);
}

int main()
{
  auto impulse = [](int s) { return s == 0 ? 1. : 0.; };
  auto one = [](int) { return 1.; };

  // Impulse responses, worked out by hand
  Values("y[n] = x[n] - 0.5x[n-2]", {1, 0, -.5, 0, 0});
  Values("x[n] - 0.5x[n-2]", {1, 0, -.5, 0, 0});
  Values("y [ n ]=x[ n ]-.5 * x[n - 2];", {1, 0, -.5, 0, 0});
  Values("y[n] = x[n] + 0.5y[n-1]", {1, .5, .25, .125});
  Values("y[n] = x[n] + y[n-1] + y[n-2]", {1, 1, 2, 3, 5, 8, 13});
  Values("y[n] = (x[n] + x[n-1] + x[n-2])/3", {1 / 3., 1 / 3., 1 / 3., 0});
  Values("w[n] = x[n] + 0.5w[n-1]; y[n] = w[n] + w[n-1]", {1, 1.5, .75, .375});
  Values("y[n] = w[n-1]; w[n] = x[n]", {0, 1, 0});
  Values("y[n] = a(x[n] - b x[n-1])", {.5, -.125, 0}, {.5, .25, 0, 0});
  Values("y[n] = x[n - 4a]", {0, 0, 1, 0}, {.5, 0, 0, 0});
  Values("y[n] = x[n - 1.25]", {0, .75, .25, 0});
  Values("y[n] = 1e-3x[n] + 2e^0*x[n-1]", {.001, 2, 0});
  // Ramp input: 1 2 3 4 5 6
  Values("y[n] = x[n]*(-1)^n", {1, -2, 3, -4}, {}, true);
  Values("y[n] = x[2floor(n/2)]", {1, 1, 3, 3, 5, 5}, {}, true);
  Values("y[n] = -x[n]^2", {-1, -4, -9}, {}, true);
  Values("y[n] = 1 - 2x[n]^2/2", {0, -3, -8}, {}, true);
  Values("y[n] = if(x[n] >= 3, 1, 0)", {0, 0, 1, 1}, {}, true);
  Values("y[n] = if(x[n] == 2 or x[n] > 3, 1, 0)", {0, 1, 0, 1}, {}, true);
  Values("y[n] = x[0]", {1, 1, 1}, {}, true);
  Values("y[n] = x[n + 4a - 2]", {1, 2, 3}, {1, 0, 0, 0}, true); // in the future at a = 1, so it stays at n
  Values("y[n] = x[n] + y[n - a]", {1, 3, 6}, {}, true);        // likewise at n-1

  Near("fir at 0 Hz, 1 - .5", GainDb("y[n] = x[n] - 0.5x[n-2]", 20), 20 * std::log10(.5), .01);
  Near("fir at sr/4, 1 + .5", GainDb("y[n] = x[n] - 0.5x[n-2]", 11999), 20 * std::log10(1.5), .01);
  Check("notch", GainDb("y[n] = x[n] - 2cos(2pi*1000/sr)x[n-1] + x[n-2]", 1000) < -90, 0);
  Near("resonator peak", GainDb("y[n] = (1-b)*(x[n] - x[n-2]) + 2b*cos(pi*a)*y[n-1] - b^2*y[n-2]", 2400, {.1, .95, 0, 0}), 0, 1);

  auto echo = Run("y[n] = x[n] + b*y[n - a*sr]", 15000, impulse, {.1, .5, 0, 0});
  Near("echo 1", echo[4800], .5, 1e-9);
  Near("echo 2", echo[9600], .25, 1e-9);
  Near("silence between", Peak(echo, 1, 4799), 0, 1e-9);

  auto tremolo = Run("p[n] = frac(p[n-1] + 4/sr); y[n] = x[n]*(1 - b*sin(pi*p[n])^2)", 48000, one, {0, .8, 0, 0});
  Near("tremolo top", tremolo[11999], 1, 1e-4);
  Near("tremolo bottom", tremolo[5999], .2, 1e-4);

  Near("unstable is bounded", Peak(Run("y[n] = x[n] + 9y[n-1]", 1000, one), 0, 1000), 1e6, 1e-3);
  Near("recovers from 1/0", Run("y[n] = 1/x[n] + y[n-1]", 3, [](int s) { return s ? 1. : 0.; })[2], 2, 1e-9);
  for (bool unstable : {true, false})
  {
    auto eq = Equation::Compile(unstable ? "y[n] = x[n] + 1.1y[n-1]" : "y[n] = x[n] + 0.9y[n-1]", kSR);
    for (int s = 0; s < 2000; s++, eq->Tick()) eq->Process(0, 1., {});
    Check("overflow only if unstable", eq->IsOverflowing() == unstable, eq->IsOverflowing());
  }

  // A copy takes over time and oscillators, but not the audio
  {
    const char* text = "p[n] = p[n-1] + 1; y[n] = p[n] + 1000n + 1e5(x[n-1] + y[n-1])";
    auto eq = Equation::Compile(text, kSR), copy = Equation::Compile(text, kSR);
    for (int s = 0; s < 10; s++, eq->Tick()) eq->Process(0, .1, {});
    copy->SyncTo(*eq);
    Near("sync", copy->Process(0, 0., {}), 10011, 1e-9);
  }

  // Chaining equals running one after the other
  const std::string lowpass = "a*x[n] + (1-a)*y[n-1]", tremolo2 = "p[n] = frac(p[n-1] + 100/sr); y[n] = x[n]*sin(pi*p[n])";
  const auto chain = Equation::Chain(Equation::Chain(lowpass, tremolo2), tremolo2 + ";");
  Check(chain.c_str(), chain == "w[n] = a*x[n] + (1-a)*w[n-1]; p[n] = frac(p[n-1] + 100/sr); v[n] = w[n]*sin(pi*p[n]); u[n] = frac(u[n-1] + 100/sr); y[n] = v[n]*sin(pi*u[n]);", 0);
  const Equation::Knobs knobs {.2, 0, 0, 0};
  auto stage = Run(lowpass, 500, one, knobs);
  for (int i = 0; i < 2; i++) stage = Run(tremolo2, 500, [&, in = stage](int s) { return in[s]; }, knobs);
  auto whole = Run(chain, 500, one, knobs);
  for (int s = 0; s < 500; s++) whole[s] -= stage[s];
  Near("chain is exact", Peak(whole, 0, 500), 0, 1e-12);

  const double root = std::sqrt(.5);
  PolesZeros("y[n] = x[n] - 0.5x[n-2]", {0, 0}, {root, -root});
  PolesZeros("y[n] = x[n] + 0.5x[n-2] + 1", {0, 0}, {{0, root}, {0, -root}});
  PolesZeros("y[n] = x[n]", {}, {});
  PolesZeros("y[n] = 0.5", {}, {});
  PolesZeros("y[n] = x[n-3]", {0, 0, 0}, {});
  PolesZeros("y[n] = x[n] + 0.5y[n-1]", {.5}, {0});
  PolesZeros("y[n] = x[n] + y[n-1]", {1}, {0});
  PolesZeros("y[n] = x[n] + 1.5y[n-1]", {1.5}, {0});
  PolesZeros("y[n] = 0.01x[n] + 100x[n-1]", {0}, {-10000});
  PolesZeros("y[n] = x[n - 1.25]", {0, 0}, {-1 / 3.});
  PolesZeros("y[n] = x[n] - x[n-1] - x[n-1]", {0}, {2});
  PolesZeros("y[n] = (1-b)*(x[n] - x[n-2]) + 2b*cos(pi*a)*y[n-1] - b^2*y[n-2]", {std::polar(.95, .1 * kTau / 2), std::polar(.95, -.1 * kTau / 2)}, {1, -1}, {.1, .95, 0, 0});
  PolesZeros("w[n] = x[n] + 0.5w[n-1]; y[n] = w[n] + 2w[n-1]", {.5}, {-2});
  PolesZeros("y[n] = w[n-1]; w[n] = x[n] + 0.25y[n-1]", {.5, -.5}, {0});
  PolesZeros("p[n] = tanh(p[n-1] + x[n]); y[n] = x[n]", {}, {});
  PolesZeros("w[n] = x[n] - 0.25w[n-2]; v[n] = w[n] + 0.25v[n-2]; y[n] = v[n] - v[n-1]", {.5, -.5, {0, .5}, {0, -.5}}, {1, 0, 0, 0});
  for (auto text : {"y[n] = x[n] + 0.9x[n-20]", "y[n] = x[n] + 0.8y[n-100]", "y[n] = x[n] + 0.7y[n-127] - 0.2y[n-3]", "y[n] = (x[n] + x[n-1] + x[n-2] + x[n-3])/3.7 + 0.3x[n - 40.3]",
                    "w[n] = 0.1x[n] + 0.9w[n-1]; v[n] = 0.1w[n] + 0.9v[n-1]; u[n] = 0.1v[n] + 0.9u[n-1]; y[n] = 0.1u[n] + 0.9y[n-1] + 0.01x[n-9]"})
    PredictsGain(text);
  const auto LTI = Equation::Transfer::kNotLTI;
  for (auto text : {"y[n] = tanh(x[n])", "y[n] = abs(x[n])", "y[n] = clamp(-1, x[n], 1)", "y[n] = round(256x[n])/256", "y[n] = x[n]*x[n-1]", "y[n] = x[n]*(-1)^n", "y[n] = x[n]*cos(2pi*440n/sr)",
                    "y[n] = x[8floor(n/8)]", "y[n] = x[n - 1 - abs(x[n])]", "p[n] = frac(p[n-1] + 12a/sr); y[n] = x[n]*(1 - b*sin(pi*p[n])^2)", "y[n] = x[n]/0"})
    NoTransfer(text, LTI);
  NoTransfer("y[n] = x[n] + b*y[n - a*sr]", Equation::Transfer::kTooLong);

  Rejects("", 0, "Type an equation");
  Rejects("y[n] = ", 7, "equals what");
  Rejects("y[n]", 4, "equals what");
  Rejects("y[n] = x[n] +", 13, "missing");
  Rejects("y[n] = x[n", 8, "needs a ]");
  Rejects("y[n] = (x[n]", 7, "needs a )");
  Rejects("y[n] = x[n])", 11, "doesn't match");
  Rejects("y[n] = (x[n)]", 11, "doesn't match");
  Rejects("y[n] = x", 7, "x[n]");
  Rejects("y[n] = x[n] + foo", 14, "unknown");
  Rejects("y[n] = x[n] + w[n-1]", 14, "not defined");
  Rejects("y[n] = x[n+1]", 7, "future");
  Rejects("y[n] = x[n] + y[n]", 14, "being calculated");
  Rejects("y[n] = w[n]; w[n] = x[n]", 7, "calculated later");
  Rejects("y[n] = x[n-96001]", 7, "too long ago");
  Rejects("w[n] = x[n]", 11, "Define the output");
  Rejects("x[n] = 2x[n]", 0, "input");
  Rejects("a[n] = x[n]", 0, "taken");
  Rejects("y[n] = a[n]", 7, "knob");
  Rejects("y[n] = x[n]; y[n] = 2", 13, "already");
  Rejects("y[n] + 0.5y[n-1] = x[n]", 0, "Start with y[n] =");
  Rejects("y = x[n]", 0, "Start with y[n] =");
  Rejects("y[n] = x[n] := 2", 12, "Unexpected");
  Rejects("y[n] = x[n] 2", 12, "operator");
  Rejects("y[n] = sin x[n]", 7, "parentheses");
  Rejects("y[n] = sin(x[n], 2)", 7, "misplaced");
  Rejects("while (1) { x[n] }", 0, "unknown");
  Rejects("y[n] = {x[n]}", 7, "Unexpected");

  {
    auto eq = Equation::Compile("y[n] = x[n] + 0.7y[n-127] - 0.2y[n-3] + x[n-128]", kSR);
    const auto start = std::chrono::steady_clock::now();
    eq->FindTransfer({});
    const double ms = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() * 1000.;
    Check("256 roots, ms", ms < 50., ms);
  }

  const auto start = std::chrono::steady_clock::now();
  Run("p[n] = frac(p[n-1] + a/sr); w[n] = x[n] + c*w[n - 20 - 500b*sin(pi*p[n])^2]; v[n] = tanh(4w[n]); y[n] = a*v[n] + (1-a)*y[n-1]", 480000, one, {.5, .5, .5, .5});
  const double v = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() * 10.;
  Check("cpu, % of a core", v < 10., v);
  return gFailures;
}
