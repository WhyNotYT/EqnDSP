#pragma once

#include <array>
#include <complex>
#include <memory>
#include <string>
#include <vector>

struct Token
{
  enum EType { kKnob, kSignal, kFunction, kNumber, kOther } type;
  size_t pos, len;
};

/** Difference equations such as "y[n] = x[n] - 0.5x[n-2]", compiled to a per-sample stereo audio process.
 *  Several can be separated by ";" to pass through signals of their own: "w[n] = x[n] + 0.5w[n-1]; y[n] = w[n] - w[n-1]" */
class Equation
{
public:
  static constexpr int kKnobs = 4;
  static constexpr double kMaxSeconds = 2.; // how far back an index can reach
  using Knobs = std::array<double, kKnobs>;

  struct Error
  {
    size_t pos = std::string::npos; // offset in the text, npos when valid
    std::string message;
  };

  using Roots = std::vector<std::complex<double>>;

  /** H(z) = gain * (z - zeros...) / (z - poles...) */
  struct Transfer
  {
    enum EKind { kValid, kNotLTI, kTooLong } kind = kValid; // only linear equations that don't change with n have a transfer function
    Roots zeros, poles;
  };
  static constexpr int kMaxOrder = 128;

  static std::vector<Token> Tokenize(const std::string& text);

  /** @param error receives the first problem in text @return nullptr if text is invalid */
  static std::unique_ptr<Equation> Compile(const std::string& text, double sampleRate, Error* error = nullptr);

  /** @return equations that feed the output of first to the input of second. Both must be valid */
  static std::string Chain(const std::string& first, const std::string& second);

  ~Equation();

  double Process(int ch, double in, const Knobs& knobs);
  void Tick(); // n++

  void SetTime(const Equation& other);
  /** Forget the past, but adopt n and the latest intermediate signals of another instance of the same equation */
  void SyncTo(const Equation& other);

  /** Not while the equation is processing */
  Transfer FindTransfer(const Knobs& knobs);

  double SampleRate() const;
  bool Uses(int knob) const;
  bool IsAnimated() const; // can the response change by itself?
  bool IsOverflowing() const; // did it recently produce something too large, or not a number?

private:
  struct Program;
  Equation(double sampleRate);
  std::unique_ptr<Program> mProgram;
};
