#include "IPlugEffect.h"
#include "IPlug_include_in_plug_src.h"
#include "Controls.h"

IPlugEffect::IPlugEffect(const InstanceInfo& info)
: Plugin(info, MakeConfig(kNumParams, 1))
{
  for (int i = 0; i < Equation::kKnobs; i++)
    GetParam(kKnobA + i)->InitDouble(std::string(1, (char) ('a' + i)).c_str(), kPresets[1].knobs[i], 0., 1., 0.0001);
  GetParam(kMix)->InitDouble("Mix", 100., 0., 100., 0.1, "%");
  GetParam(kGain)->InitDouble("Output", 0., -24., 24., 0.1, "dB");
  Compile();

  mMakeGraphicsFunc = [&]() { return MakeGraphics(*this, PLUG_WIDTH, PLUG_HEIGHT, PLUG_FPS, GetScaleForScreen(PLUG_WIDTH, PLUG_HEIGHT)); };

  mLayoutFunc = [&](IGraphics* g) {
    g->AttachCornerResizer(EUIResizerMode::Scale, false, Theme::kEdge, Theme::kGold, Theme::kGold, 14.f);
    g->EnableMouseOver(true);
    g->LoadFont("Mono", MONO_FN);

    const IRECT b = g->GetBounds();
    g->AttachPanelBackground(IPattern::CreateLinearGradient(b, EDirection::Vertical, {{Theme::kPanelTop, 0.f}, {Theme::kPanelBottom, 1.f}}));

    IRECT area = b.GetPadded(-18.f);
    const IRECT text = area.ReduceFromTop(52.f);
    area.ReduceFromTop(12.f);
    const IRECT presets = area.ReduceFromTop(38.f);
    area.ReduceFromTop(12.f);
    const IRECT knobs = area.ReduceFromBottom(98.f);
    area.ReduceFromBottom(12.f);
    const IRECT meters = area.ReduceFromBottom(92.f);
    area.ReduceFromBottom(8.f);

    g->AttachControl(new EquationControl(text, text.B + 12.f, *this));
    for (int i = 0; i < kNumPresets; i++)
      g->AttachControl(new PresetControl(presets.GetGridCell(0, i, 1, kNumPresets).GetHPadded(-4.f), *this, kPresets[i]));

    g->AttachControl(new PoleZeroControl(area.ReduceFromRight(area.H()), *this));
    area.ReduceFromRight(8.f);
    g->AttachControl(new ResponseControl(area, *this), kResponse);
    g->AttachControl(new ScopeControl(meters.GetReducedFromRight(meters.H() + 8.f)), kScope);
    g->AttachControl(new ShapeControl(meters.GetFromRight(meters.H())), kShape);

    for (int i = 0; i < kNumParams; i++)
      g->AttachControl(new KnobControl(knobs.GetGridCell(0, i, 1, kNumParams), i, *this));
  };
}

IPlugEffect::~IPlugEffect()
{
  for (auto* eq : {mNext.load(), mTrash.load(), mNow, mPrev}) delete eq;
}

void IPlugEffect::SetEquation(const std::string& text, bool undoable)
{
  if (text == mText) return;
  if (undoable) mHistory.push_back(mText);
  mText = text;
  Compile();
}

void IPlugEffect::Undo()
{
  if (mHistory.empty()) return;
  SetEquation(mHistory.back(), false);
  mHistory.pop_back();
}

void IPlugEffect::Compile()
{
  std::lock_guard<std::mutex> lock(mMutex);
  auto eq = Equation::Compile(mText, GetSampleRate(), &mError);
  if (!eq) return;
  mPlayingText = mText;
  mLatest = eq.get();
  delete mNext.exchange(eq.release());
}

Equation::Knobs IPlugEffect::GetKnobs() const
{
  Equation::Knobs knobs;
  for (int i = 0; i < Equation::kKnobs; i++) knobs[i] = GetParam(kKnobA + i)->Value();
  return knobs;
}

bool IPlugEffect::Uses(int knob)
{
  std::lock_guard<std::mutex> lock(mMutex);
  return mLatest && mLatest->Uses(knob);
}

bool IPlugEffect::IsOverflowing()
{
  std::lock_guard<std::mutex> lock(mMutex);
  return mLatest && mLatest->IsOverflowing();
}

void IPlugEffect::SyncToAudio(Equation& probe)
{
  std::lock_guard<std::mutex> lock(mMutex);
  probe.SyncTo(*mLatest);
}

void IPlugEffect::OnReset()
{
  if (mLatest && mLatest->SampleRate() == GetSampleRate()) return;
  if (mPlayingText.empty()) return;
  // Rebuild what is playing at the new rate, whatever is being typed
  const auto text = std::exchange(mText, mPlayingText);
  const auto error = mError;
  Compile();
  mText = text;
  mError = error;
}

void IPlugEffect::OnIdle()
{
  delete mTrash.exchange(nullptr);
  mSender.TransmitDataToControlsWithTags(*this, {kResponse, kScope, kShape});
}

bool IPlugEffect::SerializeState(IByteChunk& chunk) const
{
  chunk.PutStr(mPlayingText.c_str());
  return SerializeParams(chunk);
}

int IPlugEffect::UnserializeState(const IByteChunk& chunk, int startPos)
{
  WDL_String text;
  startPos = chunk.GetStr(text, startPos);
  if (startPos < 0) return startPos;
  SetEquation(text.Get(), false);
  return UnserializeParams(chunk, startPos);
}

// Transparent up to 0 dBFS, then saturates at +6 dB: half-typed equations can get loud
static double Protect(double v)
{
  const double level = std::fabs(v);
  return level <= 1. ? v : std::copysign(1. + std::tanh(level - 1.), v);
}

void IPlugEffect::ProcessBlock(sample** inputs, sample** outputs, int nFrames)
{
  if (!mPrev && !mTrash)
    if (auto* next = mNext.exchange(nullptr))
    {
      if (mNow) next->SetTime(*mNow);
      mPrev = mNow;
      mNow = next;
      mFade = mPrev ? 0. : 1.;
    }

  const int nChans = std::min(NOutChansConnected(), 2);
  const double step = 50. / GetSampleRate(); // 20 ms
  const double mix = GetParam(kMix)->Value() / 100., gain = GetParam(kGain)->DBToAmp();
  const auto knobs = GetKnobs();

  for (int s = 0; s < nFrames; s++)
  {
    for (size_t i = 0; i < knobs.size(); i++) mKnobs[i] += (knobs[i] - mKnobs[i]) * step;
    mMixGain += (mix - mMixGain) * step;
    mOutGain += (gain - mOutGain) * step;

    sample mono[2] = {}, *meter[2] = {&mono[0], &mono[1]};
    for (int c = 0; c < nChans; c++)
    {
      const double dry = inputs[c][s];
      double wet = mNow ? mNow->Process(c, dry, mKnobs) : dry;
      if (mPrev) wet = wet * mFade + mPrev->Process(c, dry, mKnobs) * (1. - mFade);
      outputs[c][s] = (dry + (Protect(wet) - dry) * mMixGain) * mOutGain;
      mono[0] += dry / nChans;
      mono[1] += outputs[c][s] / nChans;
    }
    mSender.ProcessBlock(meter, 1);

    if (mNow) mNow->Tick();
    if (mPrev)
    {
      mPrev->Tick();
      if ((mFade += step) >= 1.) mTrash = std::exchange(mPrev, nullptr);
    }
  }
}
