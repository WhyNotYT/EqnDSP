#pragma once

#include "IPlug_include_in_plug_hdr.h"
#include "ISender.h"
#include "Equation.h"

#include <atomic>
#include <mutex>

enum EParams { kKnobA = 0, kMix = kKnobA + Equation::kKnobs, kGain, kNumParams };
enum ECtrlTags { kResponse = 0, kScope, kShape };

using namespace iplug;
using namespace igraphics;

using SignalSender = IBufferSender<2, 64, 512>; // channel 0 = input, 1 = output, both as mono

class IPlugEffect final : public Plugin
{
public:
  IPlugEffect(const InstanceInfo& info);
  ~IPlugEffect();

  void ProcessBlock(sample** inputs, sample** outputs, int nFrames) override;
  void OnReset() override;
  void OnIdle() override;
  bool SerializeState(IByteChunk& chunk) const override;
  int UnserializeState(const IByteChunk& chunk, int startPos) override;

  /** Text that doesn't compile is kept for display, while the last valid equation keeps playing */
  void SetEquation(const std::string& text, bool undoable = true);
  void Undo();
  const std::string& GetText() const { return mText; }
  const std::string& GetPlayingText() const { return mPlayingText; }
  const Equation::Error& GetError() const { return mError; }
  bool IsOverflowing();

  Equation::Knobs GetKnobs() const;
  bool Uses(int knob);
  void SyncToAudio(Equation& probe);

private:
  void Compile();

  // Equations are compiled on the main thread, played on the audio thread, and handed back to be deleted
  std::atomic<Equation*> mNext {nullptr}, mTrash {nullptr};
  Equation* mNow = nullptr;  // audio thread
  Equation* mPrev = nullptr; // audio thread, fading out
  Equation* mLatest = nullptr;
  std::mutex mMutex; // guards mLatest

  std::string mText = "y[n] = x[n] - 0.5x[n-2]", mPlayingText;
  std::vector<std::string> mHistory;
  Equation::Error mError;

  Equation::Knobs mKnobs {};
  double mFade = 1., mMixGain = 1., mOutGain = 1.;
  SignalSender mSender {-100.}; // always sends
};
