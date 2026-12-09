#pragma once

#define DEFAULT_TEMPO 120

// External MIDI clock is 24 PPQN. BPM is taken from a whole quarter note.
// millis() is 1 ms, so a per-tick estimate at 120 BPM flips between 119 and 125,
// and the division ran 24 times per beat inside the clock path.
class Tempo {
public:
  // Stored in one byte: the internal clock reads it from the timer ISR.
  void setTempo(int bpm) {
    if (bpm < kMinBpm) bpm = kMinBpm;
    if (bpm > 255) bpm = 255;
    internalTempo = (byte)bpm;
  }

  // Forget the open quarter so the silence before the next clock is not a beat.
  void armExternal() {
    hasLast = false;
    clocks = 0;
    hasPending = false;
  }

  // Clock hot path: one increment. micros() runs once per beat, the division later.
  void onExternalClock() {
    if (!hasLast) {
      lastUs = micros();
      hasLast = true;
      clocks = 0;
      return;
    }

    if (++clocks < kClocksPerBeat)
      return;

    clocks = 0;
    unsigned long now = micros();
    unsigned long beatUs = now - lastUs;
    lastUs = now;

    if (beatUs < kMinBeatUs || beatUs > kMaxBeatUs)
      return;

    pendingBeatUs = beatUs;
    hasPending = true;
  }

  // One 32-bit division per quarter note, from the main loop.
  void commit() {
    if (!hasPending)
      return;

    hasPending = false;

    if (!hasPeriod) {
      periodUs = pendingBeatUs;
      hasPeriod = true;
    } else {
      periodUs = (periodUs + pendingBeatUs) >> 1;
    }

    int bpm = roundBpm(periodUs);
    if (!locked || drifted(measuredTempo, periodUs)) {
      measuredTempo = bpm;
      locked = true;
    }
  }

  int getTempo(bool external) const {
    if (external && locked)
      return measuredTempo;
    return internalTempo;
  }

private:
  static constexpr byte kClocksPerBeat = 24;
  static constexpr int kMinBpm = 20;
  static constexpr int kMaxBpm = 400;
  static constexpr int kHysteresisTenths = 7;
  static constexpr unsigned long kUsPerMinute = 60000000UL;
  static constexpr unsigned long kMinBeatUs = kUsPerMinute / kMaxBpm;
  static constexpr unsigned long kMaxBeatUs = kUsPerMinute / kMinBpm;

  int roundBpm(unsigned long period) const {
    unsigned long bpm = (kUsPerMinute + (period >> 1)) / period;
    if (bpm < kMinBpm) return kMinBpm;
    if (bpm > kMaxBpm) return kMaxBpm;
    return (int)bpm;
  }

  // Keep the shown integer until the smoothed period leaves ±0.7 BPM.
  bool drifted(int bpm, unsigned long period) const {
    unsigned long tenths = (unsigned long)bpm * 10;
    unsigned long fasterThan = period * (tenths + kHysteresisTenths);
    unsigned long slowerThan = period * (tenths - kHysteresisTenths);
    const unsigned long minuteTenths = 600000000UL;
    return minuteTenths > fasterThan || minuteTenths < slowerThan;
  }

  volatile byte internalTempo = DEFAULT_TEMPO;
  int measuredTempo = DEFAULT_TEMPO;
  unsigned long lastUs = 0;
  unsigned long periodUs = 0;
  unsigned long pendingBeatUs = 0;
  byte clocks = 0;
  bool hasLast = false;
  bool hasPeriod = false;
  bool hasPending = false;
  bool locked = false;
};
