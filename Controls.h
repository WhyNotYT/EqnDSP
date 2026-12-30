#pragma once

#include "IPlugEffect.h"
#include "IControls.h"
#include "fft.h"

#include <chrono>
#include <cstring>
#include <numeric>

namespace Theme
{
const IColor kPanelTop {255, 44, 48, 58}, kPanelBottom {255, 22, 24, 30};
const IColor kScreenTop {255, 17, 19, 25}, kScreenBottom {255, 27, 31, 40}, kEdge {255, 58, 63, 76};
const IColor kGrid {255, 42, 47, 59}, kDim {255, 104, 112, 130}, kText {255, 214, 220, 232};
const IColor kGold {255, 255, 212, 92}, kInput {255, 128, 138, 160}, kOutput {255, 70, 190, 220}, kError {255, 255, 84, 84};
const IColor kKnobs[] = {{255, 255, 122, 105}, {255, 92, 186, 255}, {255, 126, 226, 134}, {255, 196, 146, 255}};

inline IText Mono(float size, const IColor& color, EAlign align = EAlign::Center) { return IText(size, color, "Mono", align); }

inline void Screen(IGraphics& g, const IRECT& r)
{
  g.PathRoundRect(r, 7.f);
  g.PathFill(IPattern::CreateLinearGradient(r, EDirection::Vertical, {{kScreenTop, 0.f}, {kScreenBottom, 1.f}}));
  g.DrawRoundRect(kEdge, r.GetPadded(-0.5f), 7.f);
}

/** Strokes a path with a soft halo */
template <typename Path>
void Glow(IGraphics& g, const IColor& color, float thickness, Path path)
{
  for (float halo : {9.f, 5.f, 0.f})
  {
    path();
    IStrokeOptions options;
    options.mCapOption = ELineCap::Round;
    options.mJoinOption = ELineJoin::Round;
    g.PathStroke(halo ? color.WithOpacity(0.09f) : color, thickness + halo, options);
  }
}

/** @param y normalized values, evenly spaced along r */
inline void PathCurve(IGraphics& g, const IRECT& r, const std::vector<float>& y)
{
  auto at = [&](size_t i) { return r.B - y[i] * r.H(); };
  const float dx = r.W() / (y.size() - 1);
  g.PathMoveTo(r.L, at(0));
  for (size_t i = 1; i < y.size(); i++) g.PathLineTo(r.L + i * dx, at(i));
}

/** Fills between a curve and a normalized baseline */
inline void FillCurve(IGraphics& g, const IRECT& r, const std::vector<float>& y, float base, const IPattern& fill)
{
  PathCurve(g, r, y);
  g.PathLineTo(r.R, r.B - base * r.H());
  g.PathLineTo(r.L, r.B - base * r.H());
  g.PathClose();
  g.PathFill(fill);
}
} // namespace Theme

struct Preset
{
  const char* text;
  Equation::Knobs knobs;
  float (*icon)(float); // 0..1 -> 0..1
};

const Preset kPresets[] = {
  // tremolo, low pass, high pass, band pass
  {"p[n] = frac(p[n-1] + 12a/sr); y[n] = x[n]*(1 - b*sin(pi*p[n])^2)", {.4, .8, .5, .5}, [](float u) { return .5f + .5f * std::sin(u * 38.f) * (.55f - .45f * std::cos(u * 12.57f)); }},
  {"y[n] = a*x[n] + (1-a)*y[n-1]", {.1, .5, .5, .5}, [](float u) { return .75f / std::sqrt(1.f + std::pow(u * 1.5f, 12.f)) + .25f * std::exp(-std::pow((u - .58f) * 12.f, 2.f)); }},
  {"y[n] = (1-a)*(x[n] - x[n-1] + y[n-1])", {.1, .5, .5, .5}, [](float u) { return kPresets[1].icon(1.f - u); }},
  {"y[n] = (1-b)*(x[n] - x[n-2]) + 2b*cos(pi*a)*y[n-1] - b^2*y[n-2]", {.05, .95, .5, .5}, [](float u) { return std::exp(-std::pow((u - .5f) * 5.f, 2.f)); }},
  // echo, flanger, drive, crush
  {"y[n] = x[n] + b*y[n - a*sr]", {.3, .5, .5, .5}, [](float u) { return std::fmod(u * 4.f, 1.f) < .3f ? std::pow(.55f, std::floor(u * 4.f)) : 0.f; }},
  {"p[n] = frac(p[n-1] + a/sr); y[n] = x[n] + c*x[n - 20 - 500b*sin(pi*p[n])^2]", {.2, .6, .8, .5}, [](float u) { return std::fabs(std::cos(u * u * 11.f)); }},
  {"y[n] = b*tanh(50^a*x[n])", {.5, .6, .5, .5}, [](float u) { return .5f + .5f * std::tanh((u - .5f) * 9.f); }},
  {"y[n] = round(2^(8a)*x[n]) / 2^(8a)", {.3, .5, .5, .5}, [](float u) { return std::floor(u * 4.99f) / 4.f; }},
};
const int kNumPresets = (int) std::size(kPresets);

/** An inline editor: every valid keystroke is heard immediately */
class EquationControl : public IControl
{
public:
  /** @param bottom end of the space below r, where problems are explained */
  EquationControl(const IRECT& r, float bottom, IPlugEffect& plug) : IControl(IRECT(r.L, r.T, r.R, bottom)), mPlug(plug), mBox(r)
  {
    SetTargetRECT(r);
    SetTooltip("Click to edit");
  }
  ~EquationControl() { SetEditing(false); }

  void OnAttached() override
  {
    GetUI()->SetKeyHandlerFunc([this](const IKeyPress& key, bool isUp) { return mEditing && !isUp && OnEditKey(key); });
  }

  bool IsDirty() override { return IControl::IsDirty() || mEditing || mShown != mPlug.GetText() || mOverflowing != mPlug.IsOverflowing(); }

  void Draw(IGraphics& g) override
  {
    const auto& text = mShown = mPlug.GetText();
    const auto& error = mPlug.GetError();
    const bool valid = error.pos == std::string::npos;
    mOverflowing = mPlug.IsOverflowing();
    const IColor& state = valid && !mOverflowing ? Theme::kGold : Theme::kError;
    if (!mEditing) mCursor = mAnchor = text.size();
    ClampCursor();

    Theme::Screen(g, mBox);
    if (mEditing) g.DrawRoundRect(state.WithOpacity(.6f), mBox.GetPadded(-.5f), 7.f);

    const IRECT led = mBox.GetFromLeft(mBox.H());
    for (float r : {11.f, 8.f, 4.f}) g.FillCircle(state.WithOpacity(r == 4.f ? 1.f : .15f), led.MW(), led.MH(), r);

    // Shrink long equations to fit, then scroll
    mArea = mBox.GetReducedFromLeft(led.W()).GetReducedFromRight(16.f);
    IRECT measured;
    const float unit = g.MeasureText(Theme::Mono(100.f, state), "0000000000", measured) / 1000.f;
    const float size = std::clamp(mArea.W() / ((text.size() + 1) * unit), 14.f, 25.f);
    mCharWidth = size * unit;
    mScroll = std::max(0.f, (mCursor + 1) * mCharWidth - mArea.W());
    auto x = [&](size_t i) { return mArea.L + i * mCharWidth - mScroll; };

    g.PathClipRegion(mArea.GetHPadded(4.f));
    if (mCursor != mAnchor)
      g.FillRect(Theme::kKnobs[1].WithOpacity(.25f), IRECT(x(std::min(mCursor, mAnchor)), mArea.MH() - size * .7f, x(std::max(mCursor, mAnchor)), mArea.MH() + size * .7f));

    for (const auto& token : Equation::Tokenize(text))
    {
      const IColor& color = token.type == Token::kKnob ? Theme::kKnobs[text[token.pos] - 'a']
                          : token.type == Token::kSignal ? Theme::kGold
                          : token.type == Token::kFunction ? Theme::kText
                          : token.type == Token::kNumber ? Theme::kInput : Theme::kDim;
      for (size_t i = token.pos; i < token.pos + token.len; i++)
        g.DrawText(Theme::Mono(size, color), text.substr(i, 1).c_str(), IRECT(x(i), mArea.T, x(i + 1), mArea.B));
    }

    if (!valid)
    {
      const size_t from = std::min(error.pos, text.size());
      const float y = mArea.MH() + size * .75f;
      Theme::Glow(g, Theme::kError, 2.f, [&]() { g.PathMoveTo(x(from), y); g.PathLineTo(x(std::max(text.size(), from + 1)), y); });
    }
    if (mEditing && std::fmod(GetTimestamp() - mLastKey, 1.) < .55)
      g.FillRect(Theme::kText, IRECT(x(mCursor) - 1.f, mArea.MH() - size * .6f, x(mCursor) + 1.f, mArea.MH() + size * .6f));
    g.PathClipRegion();

    if (!valid || mOverflowing)
      g.DrawText(Theme::Mono(12.f, Theme::kError, EAlign::Near), valid ? "Unstable: the output grows without limit" : error.message.c_str(), IRECT(mArea.L, mBox.B, mArea.R, mRECT.B));
  }

  void OnMouseDown(float x, float y, const IMouseMod& mod) override
  {
    mCursor = IndexAt(x);
    if (!mod.S || !mEditing) mAnchor = mCursor;
    SetEditing(true);
    Touch();
  }
  void OnMouseDrag(float x, float y, float dX, float dY, const IMouseMod& mod) override { mCursor = IndexAt(x); Touch(); }
  void OnMouseDblClick(float x, float y, const IMouseMod& mod) override { mAnchor = 0; mCursor = mPlug.GetText().size(); }
  void OnMouseOver(float x, float y, const IMouseMod& mod) override { GetUI()->SetMouseCursor(ECursor::IBEAM); }
  void OnMouseOut() override { GetUI()->SetMouseCursor(ECursor::ARROW); }

private:
  void SetEditing(bool editing)
  {
    mEditing = editing;
#ifdef OS_WIN
    // Hosts look for their own shortcuts first, so ctrl-Z would undo something in the project
    if (editing) sEditor = this;
    else if (sEditor == this) sEditor = nullptr;
    if (sEditor && !sHook) sHook = SetWindowsHookExW(WH_GETMESSAGE, OnMessage, nullptr, GetCurrentThreadId());
    if (!sEditor && sHook) UnhookWindowsHookEx(std::exchange(sHook, nullptr));
#endif
  }

#ifdef OS_WIN
  static LRESULT CALLBACK OnMessage(int code, WPARAM removed, LPARAM param)
  {
    auto& msg = *(MSG*) param;
    if (code == HC_ACTION && removed == PM_REMOVE && sEditor && (msg.message == WM_KEYDOWN || msg.message == WM_KEYUP) && msg.hwnd == (HWND) sEditor->GetUI()->GetWindow())
    {
      const bool ctrl = GetKeyState(VK_CONTROL) < 0 && GetKeyState(VK_MENU) >= 0;
      if (!ctrl || (msg.wParam >= 'A' && msg.wParam <= 'Z' && std::strchr("ACVXZ", (int) msg.wParam)))
      {
        SendMessageW(msg.hwnd, msg.message, msg.wParam, msg.lParam);
        msg.message = WM_NULL;
      }
    }
    return CallNextHookEx(nullptr, code, removed, param);
  }
  static inline EquationControl* sEditor = nullptr;
  static inline HHOOK sHook = nullptr;
#endif

  static double GetTimestamp() { return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
  void Touch() { mLastKey = GetTimestamp(); SetDirty(false); }
  size_t IndexAt(float x) const { return (size_t) std::clamp((x - mArea.L + mScroll) / mCharWidth + .5f, 0.f, (float) mPlug.GetText().size()); }
  void ClampCursor() { mCursor = std::min(mCursor, mPlug.GetText().size()); mAnchor = std::min(mAnchor, mPlug.GetText().size()); }

  /** Equations copied from documents have typographic symbols. "?" is an error to look at, instead of a silent change */
  static const char* Transliterate(const char* c)
  {
    static const std::pair<const char*, const char*> symbols[] = {
      {"\u2212", "-"}, {"\u2013", "-"}, {"\u00b7", "*"}, {"\u22c5", "*"}, {"\u00d7", "*"}, {"\u03c0", "pi"},
      {"\u00a0", " "}, {"\u2009", " "}, {"\t", " "}, {"\r", ""}, {"\n", " "}
    };
    for (const auto& s : symbols)
      if (!std::strncmp(c, s.first, std::strlen(s.first))) return s.second;
    return "?";
  }

  void ReplaceSelection(const std::string& with)
  {
    auto text = mPlug.GetText();
    const size_t from = std::min(mCursor, mAnchor);
    text.replace(from, std::max(mCursor, mAnchor) - from, with);
    mPlug.SetEquation(text);
    mCursor = mAnchor = from + with.size();
  }

  bool OnEditKey(const IKeyPress& key)
  {
    ClampCursor();
    Touch();
    const size_t end = mPlug.GetText().size(), from = std::min(mCursor, mAnchor);
    auto move = [&](size_t to) { mCursor = to; if (!key.S) mAnchor = to; };

    if (key.C && !key.A) // both are AltGr, which types [ on many keyboards
    {
      WDL_String clip;
      switch (key.VK)
      {
        case kVK_A: mAnchor = 0; mCursor = end; break;
        case kVK_Z: mPlug.Undo(); mCursor = mAnchor = mPlug.GetText().size(); break;
        case kVK_C:
        case kVK_X:
          if (mCursor == mAnchor) break;
          GetUI()->SetTextInClipboard(mPlug.GetText().substr(from, std::max(mCursor, mAnchor) - from).c_str());
          if (key.VK == kVK_X) ReplaceSelection("");
          break;
        case kVK_V:
          if (GetUI()->GetTextFromClipboard(clip))
          {
            std::string text;
            for (const char* c = clip.Get(); *c; c++)
              if (*c >= ' ' && *c < 127) text += *c;
              else if ((*c & 0xC0) != 0x80) text += Transliterate(c); // the first byte of a character
            ReplaceSelection(text);
          }
          break;
        default: return false;
      }
      return true;
    }

    switch (key.VK)
    {
      case kVK_LEFT: move(mCursor ? mCursor - 1 : 0); break;
      case kVK_RIGHT: move(std::min(mCursor + 1, end)); break;
      case kVK_HOME: move(0); break;
      case kVK_END: move(end); break;
      case kVK_BACK:
        if (mCursor == mAnchor && mCursor) mAnchor--;
        ReplaceSelection("");
        break;
      case kVK_DELETE:
        if (mCursor == mAnchor && mCursor < end) mAnchor++;
        ReplaceSelection("");
        break;
      case kVK_RETURN:
      case kVK_ESCAPE: SetEditing(false); break;
      default:
        if (key.utf8[0] < ' ' || key.utf8[0] == 127 || key.utf8[1]) return false; // printable ASCII only
        ReplaceSelection(key.utf8);
    }
    return true;
  }

  IPlugEffect& mPlug;
  std::string mShown;
  IRECT mBox, mArea;
  size_t mCursor = 0, mAnchor = 0;
  float mCharWidth = 1.f, mScroll = 0.f;
  double mLastKey = 0.;
  bool mEditing = false, mOverflowing = false;
};

/** Click to load an equation, shift-click to feed the current one into it */
class PresetControl : public IControl
{
public:
  PresetControl(const IRECT& r, IPlugEffect& plug, const Preset& preset) : IControl(r), mPlug(plug), mPreset(preset) {}

  bool IsDirty() override { return IControl::IsDirty() || mActive != (mPlug.GetText() == mPreset.text); }

  void Draw(IGraphics& g) override
  {
    mActive = mPlug.GetText() == mPreset.text;
    const IColor color = mActive ? Theme::kGold : mMouseIsOver ? Theme::kText : Theme::kDim;
    g.PathRoundRect(mRECT.GetPadded(-.5f), 7.f);
    g.PathFill(IPattern::CreateLinearGradient(mRECT, EDirection::Vertical, {{Theme::kEdge.WithOpacity(mMouseIsOver || mActive ? .9f : .5f), 0.f}, {Theme::kGrid.WithOpacity(.5f), 1.f}}));
    if (mActive) g.DrawRoundRect(Theme::kGold.WithOpacity(.5f), mRECT.GetPadded(-.5f), 7.f);

    std::vector<float> y(120);
    for (size_t i = 0; i < y.size(); i++) y[i] = mPreset.icon(i / (y.size() - 1.f));
    const IRECT icon = mRECT.GetCentredInside(46.f, 16.f);
    if (mActive) Theme::Glow(g, color, 2.f, [&]() { Theme::PathCurve(g, icon, y); });
    else { Theme::PathCurve(g, icon, y); g.PathStroke(color, 1.8f); }
  }

  void OnMouseDown(float x, float y, const IMouseMod& mod) override
  {
    if (mod.S)
    {
      mPlug.SetEquation(Equation::Chain(mPlug.GetPlayingText(), mPreset.text));
      return;
    }
    mPlug.SetEquation(mPreset.text);
    for (int i = 0; i < Equation::kKnobs; i++)
      GetUI()->ForControlWithParam(kKnobA + i, [&](IControl* pControl) {
        if (pControl->GetTag() == kResponse) return; // follows the knobs
        pControl->SetValueFromUserInput(mPreset.knobs[i]);
      });
  }

private:
  IPlugEffect& mPlug;
  const Preset& mPreset;
  bool mActive = false;
};

/** The spectra of the input and output, and the equation's own frequency response.
 *  The handle moves knobs a and b. It sits where a is the angular frequency: w = pi*a, the Nyquist frequency at 1 */
class ResponseControl : public IControl
{
  static constexpr int kPoints = 300, kFFTSize = 4096, kProbeSize = 8192;
  static constexpr float kRangeDb = 30.f;

public:
  ResponseControl(const IRECT& r, IPlugEffect& plug) : IControl(r, {kKnobA, kKnobA + 1}), mPlug(plug) { WDL_fft_init(); }

  bool IsDirty() override { return true; }

  void Draw(IGraphics& g) override
  {
    Theme::Screen(g, mRECT);
    const IRECT r = mRECT.GetPadded(-1.f);
    g.PathClipRegion(r);

    for (int i = 2; i < 200; i++) // 20, 30, .. 100, 200, .. 20k
    {
      const int digit = i % 10;
      if (!digit) continue;
      const float x = r.L + r.W() * std::log10(digit * std::pow(10.f, i / 10 + 1.f) / 20.f) / 3.f;
      if (x > r.R - 2.f) break;
      g.DrawVerticalLine(Theme::kGrid.WithOpacity(digit == 1 ? 1.f : .4f), x, r.T, r.B);
      if (digit == 1) g.DrawText(Theme::Mono(11.f, Theme::kDim), i / 10 == 1 ? "100" : i / 10 == 2 ? "1k" : "10k", IRECT(x + 4.f, r.B - 18.f, x + 34.f, r.B - 4.f));
    }
    for (int i = 1; i < 6; i++) g.DrawHorizontalLine(Theme::kGrid.WithOpacity(i == 3 ? 1.f : .5f), r.T + r.H() * i / 6.f, r.L, r.R);

    UpdateSpectrum();
    const IRECT meter = r.GetVPadded(2.f); // hides silence below the edge
    for (int c = 0; c < 2; c++)
    {
      const IColor& color = c ? Theme::kOutput : Theme::kInput;
      Theme::FillCurve(g, meter, mSpectrum[c], 0.f, IPattern::CreateLinearGradient(r, EDirection::Vertical, {{color.WithOpacity(.45f), 0.f}, {color.WithOpacity(.08f), 1.f}}));
      Theme::PathCurve(g, meter, mSpectrum[c]);
      g.PathStroke(color.WithOpacity(c ? .9f : .45f), 1.2f);
    }

    UpdateResponse();
    Theme::FillCurve(g, r, mResponse, .5f, Theme::kGold.WithOpacity(.12f));
    Theme::Glow(g, Theme::kGold, 2.2f, [&]() { Theme::PathCurve(g, r, mResponse); });

    if (mPlug.Uses(0) || mPlug.Uses(1))
    {
      const float a = (float) GetValue(0), size = mMouseIsOver ? 8.f : 6.5f;
      const float at = std::clamp(std::log10(std::max(a * Nyquist(), 20.f) / 20.f) / 3.f, 0.f, 1.f);
      const float x = r.L + at * r.W(), y = std::clamp(r.B - mResponse[(size_t) (at * (kPoints - 1))] * r.H(), r.T + 14.f, r.B - 14.f);
      for (float halo : {14.f, 9.f}) g.FillCircle(Theme::kKnobs[0].WithOpacity(.15f), x, y, size + halo);
      g.FillCircle(Theme::kKnobs[0], x, y, size);
      g.DrawCircle(COLOR_WHITE, x, y, size, nullptr, 2.f);
    }
    g.PathClipRegion();
  }

  void OnMouseDown(float x, float y, const IMouseMod& mod) override { OnMouseDrag(x, y, 0.f, 0.f, mod); }
  void OnMouseDrag(float x, float y, float dX, float dY, const IMouseMod& mod) override
  {
    SetValue(std::clamp(20.f * std::pow(1000.f, (x - mRECT.L) / mRECT.W()) / Nyquist(), 0.f, 1.f), 0);
    SetValue(std::clamp(GetValue(1) - dY / mRECT.H(), 0., 1.), 1);
    SetDirty(true);
  }

  void OnMsgFromDelegate(int msgTag, int dataSize, const void* pData) override
  {
    IByteStream stream(pData, dataSize);
    ISenderData<2, SignalSender::TDataPacket> d;
    stream.Get(&d, 0);
    for (int c = 0; c < 2; c++)
    {
      std::rotate(mSignal[c].begin(), mSignal[c].begin() + d.vals[c].size(), mSignal[c].end());
      std::copy(d.vals[c].begin(), d.vals[c].end(), mSignal[c].end() - d.vals[c].size());
    }
  }

private:
  float Nyquist() const { return (float) mPlug.GetSampleRate() / 2.f; }

  /** @return the magnitudes of a signal at kPoints from 20 Hz to 20 kHz. The signal's size must be a power of 2 */
  std::vector<float> Analyze(const std::vector<float>& signal) const
  {
    const int size = (int) signal.size();
    std::vector<WDL_FFT_COMPLEX> bins(size);
    for (int i = 0; i < size; i++) bins[i] = {signal[i], 0.f};
    WDL_fft(bins.data(), size, false);
    auto mag = [&](int bin) { const auto& b = bins[WDL_fft_permute(size, std::min(bin, size / 2))]; return std::hypot(b.re, b.im); };
    auto binAt = [&](float point) { return 20.f * std::pow(1000.f, point / (kPoints - 1)) * size / (float) mPlug.GetSampleRate(); };

    std::vector<float> out(kPoints);
    for (int p = 0; p < kPoints; p++)
    {
      const float from = binAt(p - .5f), to = binAt(p + .5f), centre = binAt((float) p);
      const float frac = centre - std::floor(centre), blend = .5f - .5f * std::cos(PI * frac);
      out[p] = mag((int) centre) * (1.f - blend) + mag((int) centre + 1) * blend;
      for (int bin = (int) from + 1; bin < to; bin++) out[p] = std::max(out[p], mag(bin));
    }
    return out;
  }

  void UpdateSpectrum()
  {
    for (int c = 0; c < 2; c++)
    {
      auto windowed = mSignal[c];
      for (int i = 0; i < kFFTSize; i++) windowed[i] *= (.5f - .5f * std::cos(2.f * PI * i / kFFTSize)) * 4.f / kFFTSize;
      const auto mags = Analyze(windowed);
      for (int p = 0; p < kPoints; p++)
      {
        const float tilt = 4.5f * (10.f * p / (kPoints - 1) - 5.6f); // dB per octave around 1 kHz, evens out music
        const float mag = (mags[std::max(p - 1, 0)] + 2.f * mags[p] + mags[std::min(p + 1, kPoints - 1)]) / 4.f;
        const float level = std::clamp((20.f * std::log10(mag + 1e-9f) + tilt + 84.f) / 90.f, 0.f, 1.f);
        mSpectrum[c][p] = std::max(level, mSpectrum[c][p] - .012f);
      }
    }
  }

  /** Finds the response by playing an impulse through a silent copy of the equation, right now if it changes over time */
  void UpdateResponse()
  {
    const auto knobs = mPlug.GetKnobs();
    const bool changed = mProbeText != mPlug.GetPlayingText() || !mProbe || mProbe->SampleRate() != mPlug.GetSampleRate();
    if (changed) mProbe = Equation::Compile(mProbeText = mPlug.GetPlayingText(), mPlug.GetSampleRate());
    if (!mProbe || (!changed && knobs == mProbeKnobs && !(mProbe->IsAnimated() && ++mFrame % 2))) return;
    mProbeKnobs = knobs;

    constexpr float kLevel = .25f;
    std::vector<double> output(kProbeSize);
    std::vector<float> response(kProbeSize);
    for (double level : {0., (double) kLevel}) // subtract whatever the equation plays by itself
    {
      mPlug.SyncToAudio(*mProbe);
      for (int s = 0; s < kProbeSize; s++, mProbe->Tick())
        output[s] = mProbe->Process(0, s ? 0. : level, knobs) - output[s];
    }
    for (int s = 0; s < kProbeSize; s++) response[s] = (float) output[s];
    for (int s = kProbeSize / 2; s < kProbeSize; s++) response[s] *= 2.f - 2.f * s / kProbeSize;

    const auto mags = Analyze(response);
    for (int p = 0; p < kPoints; p++)
      mResponse[p] = std::clamp(.5f + 20.f * std::log10(mags[p] / kLevel + 1e-9f) / (2.f * kRangeDb), -.1f, 1.1f);
  }

  IPlugEffect& mPlug;
  std::unique_ptr<Equation> mProbe;
  std::string mProbeText;
  Equation::Knobs mProbeKnobs {};
  int mFrame = 0;
  std::vector<float> mResponse = std::vector<float>(kPoints, .5f);
  std::array<std::vector<float>, 2> mSignal {std::vector<float>(kFFTSize), std::vector<float>(kFFTSize)};
  std::array<std::vector<float>, 2> mSpectrum {std::vector<float>(kPoints), std::vector<float>(kPoints)};
};

/** The z-plane: poles are crosses, zeros are circles. Poles on or outside of the unit circle are unstable */
class PoleZeroControl : public IControl
{
public:
  PoleZeroControl(const IRECT& r, IPlugEffect& plug) : IControl(r), mPlug(plug) { mIgnoreMouse = true; }

  bool IsDirty() override
  {
    return IControl::IsDirty() || !mEquation || mText != mPlug.GetPlayingText() || mKnobs != mPlug.GetKnobs() || mEquation->SampleRate() != mPlug.GetSampleRate();
  }

  void Draw(IGraphics& g) override
  {
    Update();
    Theme::Screen(g, mRECT);
    g.PathClipRegion(mRECT.GetPadded(-1.f));

    // Zoom out for far roots, up to a point
    double farthest = 1.;
    for (const auto* roots : {&mTransfer.zeros, &mTransfer.poles})
      for (const auto& root : *roots) farthest = std::max(farthest, std::abs(root));
    const float edge = mRECT.W() / 2.f - 12.f, unit = edge / (float) std::min(farthest * 1.12, 3.);
    const float cx = mRECT.MW(), cy = mRECT.MH();

    g.DrawHorizontalLine(Theme::kGrid, cy, mRECT.L, mRECT.R);
    g.DrawVerticalLine(Theme::kGrid, cx, mRECT.T, mRECT.B);
    g.DrawText(Theme::Mono(11.f, Theme::kDim), "Re", IRECT(mRECT.R - 22.f, cy + 2.f, mRECT.R - 4.f, cy + 16.f));
    g.DrawText(Theme::Mono(11.f, Theme::kDim), "Im", IRECT(cx + 3.f, mRECT.T + 4.f, cx + 21.f, mRECT.T + 18.f));
    g.FillCircle(Theme::kGold.WithOpacity(.05f), cx, cy, unit);
    g.DrawCircle(Theme::kDim, cx, cy, unit, nullptr, 1.2f);

    if (mTransfer.kind != Equation::Transfer::kValid)
    {
      const bool tooLong = mTransfer.kind == Equation::Transfer::kTooLong;
      const IRECT text = mRECT.GetMidVPadded(18.f);
      g.FillRect(Theme::kScreenBottom, text.GetHPadded(-1.f));
      g.DrawText(Theme::Mono(12.f, Theme::kDim), tooLong ? "Too many to draw:" : "No poles and zeros:", text.GetFromTop(18.f));
      g.DrawText(Theme::Mono(12.f, Theme::kDim), tooLong ? "one for every sample of delay" : "not linear and time-invariant", text.GetFromBottom(18.f));
    }

    for (bool pole : {false, true})
      for (const auto& [root, count] : Group(pole ? mTransfer.poles : mTransfer.zeros))
      {
        const double size = std::abs(root);
        const bool visible = size * unit <= edge;
        const auto at = visible ? root : root * (edge / unit / size); // waits at the edge
        const float x = cx + (float) at.real() * unit, y = cy - (float) at.imag() * unit, r = 5.f;
        const IColor color = (!pole ? Theme::kText : size > 1. - 1e-7 ? Theme::kError : Theme::kGold).WithOpacity(visible ? 1.f : .4f);
        if (pole)
          Theme::Glow(g, color, 2.f, [&]() { g.PathMoveTo(x - r, y - r); g.PathLineTo(x + r, y + r); g.PathMoveTo(x + r, y - r); g.PathLineTo(x - r, y + r); });
        else
          g.DrawCircle(color, x, y, r + 1.f, nullptr, 2.f);
        if (count > 1) // poles count above, zeros below
          g.DrawText(Theme::Mono(12.f, color), std::to_string(count).c_str(), IRECT(x + 6.f, y + (pole ? -17.f : 4.f), x + 26.f, y + (pole ? -4.f : 17.f)));
      }
    g.PathClipRegion();
  }

private:
  void Update()
  {
    const auto knobs = mPlug.GetKnobs();
    if (!mEquation || mText != mPlug.GetPlayingText() || mEquation->SampleRate() != mPlug.GetSampleRate())
      mEquation = Equation::Compile(mText = mPlug.GetPlayingText(), mPlug.GetSampleRate());
    else if (mKnobs == knobs) return;
    mKnobs = knobs;
    if (mEquation) mTransfer = mEquation->FindTransfer(knobs);
  }

  /** Counts roots in the same place */
  static std::vector<std::pair<std::complex<double>, int>> Group(const Equation::Roots& roots)
  {
    std::vector<std::pair<std::complex<double>, int>> groups;
    for (const auto& root : roots)
    {
      auto same = std::find_if(groups.begin(), groups.end(), [&](const auto& group) { return std::abs(group.first - root) < 2e-3; });
      if (same == groups.end()) groups.push_back({root, 1});
      else same->second++;
    }
    return groups;
  }

  IPlugEffect& mPlug;
  std::unique_ptr<Equation> mEquation;
  std::string mText;
  Equation::Knobs mKnobs {};
  Equation::Transfer mTransfer;
};

/** Scrolling levels: tremolo shows as waves, delay as echoes */
class ScopeControl : public IControl
{
  static constexpr int kColumns = 400;

public:
  ScopeControl(const IRECT& r) : IControl(r) { mIgnoreMouse = true; }

  void Draw(IGraphics& g) override
  {
    Theme::Screen(g, mRECT);
    g.PathClipRegion(mRECT.GetPadded(-1.f));
    const IRECT r = mRECT.GetVPadded(2.f); // hides silence below the edge
    for (int c = 0; c < 2; c++)
    {
      const IColor& color = c ? Theme::kOutput : Theme::kInput;
      Theme::FillCurve(g, r, mPeaks[c], 0.f, IPattern::CreateLinearGradient(r, EDirection::Vertical, {{color.WithOpacity(.5f), 0.f}, {color.WithOpacity(.12f), 1.f}}));
    }
    Theme::Glow(g, Theme::kOutput, 1.4f, [&]() { Theme::PathCurve(g, r, mPeaks[1]); });
    g.PathClipRegion();
  }

  void OnMsgFromDelegate(int msgTag, int dataSize, const void* pData) override
  {
    IByteStream stream(pData, dataSize);
    ISenderData<2, SignalSender::TDataPacket> d;
    stream.Get(&d, 0);
    for (int c = 0; c < 2; c++)
    {
      const float peak = std::accumulate(d.vals[c].begin(), d.vals[c].end(), 0.f, [](float p, float v) { return std::max(p, std::fabs(v)); });
      mPeaks[c].erase(mPeaks[c].begin());
      mPeaks[c].push_back(std::min(std::sqrt(peak) * .95f, 1.f));
    }
    SetDirty(false);
  }

private:
  std::array<std::vector<float>, 2> mPeaks {std::vector<float>(kColumns), std::vector<float>(kColumns)};
};

/** Input against output: gain is a slope, drive an S, filters an ellipse */
class ShapeControl : public IControl
{
public:
  ShapeControl(const IRECT& r) : IControl(r) { mIgnoreMouse = true; }

  void Draw(IGraphics& g) override
  {
    Theme::Screen(g, mRECT);
    const IRECT r = mRECT.GetPadded(-8.f);
    g.DrawVerticalLine(Theme::kGrid, r.MW(), r.T, r.B);
    g.DrawHorizontalLine(Theme::kGrid, r.MH(), r.L, r.R);
    for (size_t i = 0; i < mIn.size(); i++)
    {
      const float x = r.MW() + r.W() * .5f * mIn[i] / mScale, y = r.MH() - r.H() * .5f * mOut[i] / mScale;
      i ? g.PathLineTo(x, y) : g.PathMoveTo(x, y);
    }
    g.PathStroke(Theme::kGold.WithOpacity(.8f), 1.3f);
  }

  void OnMsgFromDelegate(int msgTag, int dataSize, const void* pData) override
  {
    IByteStream stream(pData, dataSize);
    ISenderData<2, SignalSender::TDataPacket> d;
    stream.Get(&d, 0);
    mIn = d.vals[0];
    mOut = d.vals[1];
    mScale = std::max(mScale * .98f, .02f); // zoom to the recent peak
    for (int i = 0; i < (int) mIn.size(); i++) mScale = std::max({mScale, std::fabs(mIn[i]), std::fabs(mOut[i])});
    SetDirty(false);
  }

private:
  SignalSender::TDataPacket mIn {}, mOut {};
  float mScale = 1.f;
};

/** Shows its symbol, or its value while in use. Knobs that the equation doesn't mention are dimmed */
class KnobControl : public IKnobControlBase
{
public:
  KnobControl(const IRECT& r, int paramIdx, IPlugEffect& plug) : IKnobControlBase(r, paramIdx), mPlug(plug) {}

  bool IsDirty() override { return IKnobControlBase::IsDirty() || mUsed != IsUsed(); }

  void Draw(IGraphics& g) override
  {
    mUsed = IsUsed();
    const int idx = GetParamIdx();
    const IColor color = (idx < kMix ? Theme::kKnobs[idx] : Theme::kGold).WithOpacity(mUsed ? 1.f : .25f);
    const float cx = mRECT.MW(), cy = mRECT.MH() + 3.f, radius = mRECT.H() * .44f, body = radius - 9.f;
    const float zero = idx == kGain ? 0.f : -135.f, angle = -135.f + 270.f * (float) GetValue();

    g.DrawArc(Theme::kGrid, cx, cy, radius, -135.f, 135.f, nullptr, 4.f);
    if (std::fabs(angle - zero) > 1.f)
      Theme::Glow(g, color, 4.f, [&]() { g.PathClear(); g.PathArc(cx, cy, radius, std::min(zero, angle), std::max(zero, angle)); });

    for (float shadow : {5.f, 3.f, 1.f}) g.FillCircle(COLOR_BLACK.WithOpacity(.14f), cx, cy + 3.f, body + shadow);
    const IRECT cap(cx - body, cy - body, cx + body, cy + body);
    g.PathCircle(cx, cy, body);
    g.PathFill(IPattern::CreateLinearGradient(cap, EDirection::Vertical, {{IColor(255, mMouseIsOver ? 92 : 80, 88, 104), 0.f}, {IColor(255, 34, 37, 46), 1.f}}));
    g.PathCircle(cx, cy, body - 2.f);
    g.PathFill(IPattern::CreateLinearGradient(cap, EDirection::Vertical, {{IColor(255, 58, 63, 76), 0.f}, {IColor(255, 40, 44, 54), 1.f}}));
    g.DrawRadialLine(color, cx, cy, angle, body - 9.f, body - 2.f, nullptr, 3.f);

    if (mMouseIsOver || mMouseDown)
    {
      WDL_String value;
      if (idx < kMix) value.SetFormatted(16, "%.3f", GetParam()->Value());
      else value.SetFormatted(16, idx == kMix ? "%.0f%%" : "%+.1f", GetParam()->Value());
      g.DrawText(Theme::Mono(14.f, Theme::kText), value.Get(), cap);
    }
    else if (idx < kMix)
      g.DrawText(Theme::Mono(23.f, color), std::string(1, (char) ('a' + idx)).c_str(), cap);
    else if (idx == kMix) // half full
    {
      g.DrawCircle(Theme::kText, cx, cy, 8.f, nullptr, 1.8f);
      g.FillArc(Theme::kText, cx, cy, 8.f, 0.f, 180.f);
    }
    else // speaker
    {
      g.FillRect(Theme::kText, IRECT(cx - 9.f, cy - 3.f, cx - 4.f, cy + 3.f));
      g.FillTriangle(Theme::kText, cx - 7.f, cy, cx, cy - 7.f, cx, cy + 7.f);
      for (float r : {5.f, 9.f}) g.DrawArc(Theme::kText, cx + 1.f, cy, r, 45.f, 135.f, nullptr, 1.8f);
    }
  }

private:
  bool IsUsed() const { return GetParamIdx() >= kMix || mPlug.Uses(GetParamIdx()); }
  IPlugEffect& mPlug;
  bool mUsed = true;
};
