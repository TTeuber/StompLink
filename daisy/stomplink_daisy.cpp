// StompLink Daisy firmware for the Hothouse DIY DSP Platform
// Copyright (C) 2026 Tyler Teuber <tyler.teuber@gmail.com>
//
// This program is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, either version 3 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program.  If not, see <https://www.gnu.org/licenses/>.
//
// Overdrive -> tremolo -> delay chain, controllable both from the physical
// Hothouse controls and over USB CDC (see common/stomplink_proto.h). The
// pedal streams control/state changes upstream so an ESP32-S3 bridge can
// mirror them on an OLED and a web UI.
//
// Physical controls:
//   KNOB 1  overdrive drive        KNOB 4  tremolo depth
//   KNOB 2  overdrive level        KNOB 5  delay time
//   KNOB 3  tremolo rate           KNOB 6  delay mix
//   SWITCH 1  overdrive on (up) / off        SWITCH 2  trem wave sin/sq/ramp
//   SWITCH 3  delay on (up) / off
//   FOOTSWITCH 1  global bypass    FOOTSWITCH 2  tap tempo
//   (delay feedback is web-controlled only; tremolo is "disabled" musically
//   by turning its depth to zero)
//
// Ownership arbitration: a web write marks a parameter web-owned; moving the
// corresponding physical control reclaims it. The owner mask travels in every
// 'S' line so the UI can annotate params that the hardware currently owns.

#include <cmath>

#include "daisysp.h"
#include "hothouse.h"
#include "stomplink_proto.h"

using clevelandmusicco::Hothouse;
using daisy::AudioHandle;
using daisy::Led;
using daisy::SaiHandle;
using daisy::System;
using daisy::UsbHandle;
using daisysp::DelayLine;
using daisysp::fonepole;
using daisysp::Oscillator;
using daisysp::Overdrive;
using daisysp::Tremolo;

Hothouse hw;

static const char kFwVersion[] = "daisy-0.1.0";

// --- Parameter state (shared main loop <-> audio callback) -----------------
// Written by the main loop (USB) and by control scanning; read in the audio
// callback. Single-word volatile reads/writes are atomic on the M7.
volatile float param_target[SL_PARAM_COUNT];
volatile bool effect_on[SL_EFFECT_COUNT] = {false, true, false};
volatile bool bypass = true;
volatile uint8_t owner_mask = 0;  // bit set = web-owned

// Delay time bounds (ms); param SL_P_DL_TIME maps linearly across this range
constexpr float kDelayMinMs = 50.0f;
constexpr float kDelayMaxMs = 1000.0f;
constexpr size_t kDelayMaxSamples = 48192;  // > 1 s at 48 kHz

// --- Footswitch events (audio-callback context -> main loop) ---------------
constexpr size_t kFsQueueSize = 8;  // power of two
volatile uint8_t fs_queue[kFsQueueSize];  // (idx << 4) | event
volatile size_t fs_head = 0, fs_tail = 0;

static void PushFsEvent(uint8_t idx, uint8_t event) {
  size_t next = (fs_head + 1) & (kFsQueueSize - 1);
  if (next != fs_tail) {
    fs_queue[fs_head] = (uint8_t)((idx << 4) | event);
    fs_head = next;
  }
}

// Tap tempo bookkeeping (audio-callback context)
volatile uint32_t last_tap_ms = 0;

static void ApplyTapInterval(uint32_t interval_ms) {
  if (interval_ms < (uint32_t)kDelayMinMs || interval_ms > (uint32_t)kDelayMaxMs) {
    return;
  }
  float norm = ((float)interval_ms - kDelayMinMs) / (kDelayMaxMs - kDelayMinMs);
  param_target[SL_P_DL_TIME] = norm;
  owner_mask &= (uint8_t)~(1u << SL_P_DL_TIME);  // tap is a physical control
}

static void HandleTap() {
  uint32_t now = System::GetNow();
  if (last_tap_ms != 0) {
    ApplyTapInterval(now - last_tap_ms);
  }
  last_tap_ms = now;
}

static void OnFootswitchPress(Hothouse::Switches fsw) {
  if (fsw == Hothouse::FOOTSWITCH_1) {
    bypass = !bypass;
    PushFsEvent(0, SL_FS_PRESS);
  } else {
    HandleTap();
    PushFsEvent(1, SL_FS_PRESS);
  }
}

static void OnFootswitchDouble(Hothouse::Switches fsw) {
  PushFsEvent(fsw == Hothouse::FOOTSWITCH_1 ? 0 : 1, SL_FS_DOUBLE);
}

static void OnFootswitchLong(Hothouse::Switches fsw) {
  PushFsEvent(fsw == Hothouse::FOOTSWITCH_1 ? 0 : 1, SL_FS_LONG);
}

Hothouse::FootswitchCallbacks fs_callbacks = {
    OnFootswitchPress, OnFootswitchDouble, OnFootswitchLong};

// --- USB RX ring (interrupt context -> main loop) ---------------------------
constexpr size_t kRxBufSize = 512;  // power of two
uint8_t rx_buf[kRxBufSize];
volatile size_t rx_head = 0, rx_tail = 0;

static void UsbReceiveCallback(uint8_t* buff, uint32_t* len) {
  for (uint32_t i = 0; i < *len; ++i) {
    size_t next = (rx_head + 1) & (kRxBufSize - 1);
    if (next == rx_tail) break;  // full; drop the rest
    rx_buf[rx_head] = buff[i];
    rx_head = next;
  }
}

static void UsbSend(const char* buf, int len) {
  if (len <= 0) return;
  // TransmitInternal drops the write if the IN endpoint is still busy with
  // the previous transfer; retry briefly so bursts (e.g. the '?' replay of
  // all knob/toggle lines) don't lose lines. Called from the main loop only.
  for (int attempt = 0; attempt < 10; ++attempt) {
    if (hw.seed.usb_handle.TransmitInternal(
            reinterpret_cast<uint8_t*>(const_cast<char*>(buf)),
            (size_t)len) == UsbHandle::Result::OK) {
      return;
    }
    System::Delay(1);
  }
}

// --- DSP -------------------------------------------------------------------
Overdrive overdrive;
Tremolo tremolo;
DelayLine<float, kDelayMaxSamples> DSY_SDRAM_BSS delay_line;

float sample_rate = 48000.0f;

// Audio-callback-local smoothed values
float sm_drive = 0.0f, sm_level = 0.5f, sm_depth = 0.0f, sm_mix = 0.0f,
      sm_feedback = 0.0f, sm_delay_samples = 4800.0f;
float trem_rate_hz = 2.0f;
int trem_wave = Oscillator::WAVE_SIN;

Led led_bypass, led_tempo;

static float DelayTimeSamples(float norm) {
  float ms = kDelayMinMs + norm * (kDelayMaxMs - kDelayMinMs);
  return ms * 0.001f * sample_rate;
}

static int QuantizeWave(float v) {
  if (v < 0.3333f) return Oscillator::WAVE_SIN;
  if (v < 0.6667f) return Oscillator::WAVE_SQUARE;
  return Oscillator::WAVE_RAMP;
}

static void AudioCallback(AudioHandle::InputBuffer in,
                          AudioHandle::OutputBuffer out, size_t size) {
  hw.ProcessAllControls();

  // Block-rate parameter updates
  trem_rate_hz = 0.5f * powf(24.0f, param_target[SL_P_TR_RATE]);  // 0.5..12 Hz
  tremolo.SetFreq(trem_rate_hz);
  int wave = QuantizeWave(param_target[SL_P_TR_WAVE]);
  if (wave != trem_wave) {
    trem_wave = wave;
    tremolo.SetWaveform(wave);
  }

  bool od_on = effect_on[SL_EFFECT_OD];
  bool tr_on = effect_on[SL_EFFECT_TR];
  bool dl_on = effect_on[SL_EFFECT_DL];
  bool byp = bypass;

  float delay_target_samples = DelayTimeSamples(param_target[SL_P_DL_TIME]);

  for (size_t i = 0; i < size; ++i) {
    fonepole(sm_drive, param_target[SL_P_OD_DRIVE], 0.002f);
    fonepole(sm_level, param_target[SL_P_OD_LEVEL], 0.002f);
    fonepole(sm_depth, param_target[SL_P_TR_DEPTH], 0.002f);
    fonepole(sm_mix, param_target[SL_P_DL_MIX], 0.002f);
    fonepole(sm_feedback, param_target[SL_P_DL_FEEDBACK], 0.002f);
    // Slow glide on delay time to avoid zipper/pitch artifacts
    fonepole(sm_delay_samples, delay_target_samples, 0.0002f);

    float dry = in[0][i];
    float sig = dry;

    if (byp) {
      out[0][i] = out[1][i] = dry;
      continue;
    }

    if (od_on) {
      overdrive.SetDrive(0.3f + sm_drive * 0.5f);  // usable range of the model
      sig = overdrive.Process(sig) * (0.1f + sm_level * 1.9f);
    }

    if (tr_on && sm_depth > 0.001f) {
      tremolo.SetDepth(sm_depth);
      sig = tremolo.Process(sig);
    }

    if (dl_on) {
      delay_line.SetDelay(sm_delay_samples);
      float echo = delay_line.Read();
      delay_line.Write(sig + echo * sm_feedback * 0.98f);
      sig = sig * (1.0f - sm_mix * 0.5f) + echo * sm_mix;
    }

    out[0][i] = out[1][i] = sig;
  }
}

// --- Control scanning / reporting (main loop) -------------------------------

// Knob index -> parameter mapping (255 = unmapped)
static const uint8_t kKnobParam[Hothouse::KNOB_LAST] = {
    SL_P_OD_DRIVE, SL_P_OD_LEVEL, SL_P_TR_RATE,
    SL_P_TR_DEPTH, SL_P_DL_TIME,  SL_P_DL_MIX,
};
constexpr float kKnobReclaimThreshold = 0.01f;

float knob_last[Hothouse::KNOB_LAST];
Hothouse::ToggleswitchPosition toggle_last[3];
bool state_dirty = true;

static void SendStateLine() {
  sl_state_t s;
  for (int p = 0; p < SL_PARAM_COUNT; ++p) s.params[p] = param_target[p];
  s.enable_mask = 0;
  for (int fx = 0; fx < SL_EFFECT_COUNT; ++fx) {
    if (effect_on[fx]) s.enable_mask |= (uint8_t)(1u << fx);
  }
  s.owner_mask = owner_mask;
  s.bypass = bypass ? 1 : 0;
  char buf[SL_MAX_LINE];
  UsbSend(buf, sl_fmt_state(buf, sizeof(buf), &s));
}

static void ApplyToggle(int idx, Hothouse::ToggleswitchPosition pos) {
  switch (idx) {
    case 0:
      effect_on[SL_EFFECT_OD] = (pos == Hothouse::TOGGLESWITCH_UP);
      break;
    case 1: {
      float v = pos == Hothouse::TOGGLESWITCH_UP     ? 0.0f
                : pos == Hothouse::TOGGLESWITCH_MIDDLE ? 0.5f
                                                       : 1.0f;
      param_target[SL_P_TR_WAVE] = v;
      owner_mask &= (uint8_t)~(1u << SL_P_TR_WAVE);
      break;
    }
    case 2:
      effect_on[SL_EFFECT_DL] = (pos == Hothouse::TOGGLESWITCH_UP);
      break;
  }
}

static void ScanPhysicalControls(bool startup) {
  char buf[SL_MAX_LINE];

  for (int k = 0; k < Hothouse::KNOB_LAST; ++k) {
    float v = hw.GetKnobValue((Hothouse::Knob)k);
    if (startup || fabsf(v - knob_last[k]) > kKnobReclaimThreshold) {
      knob_last[k] = v;
      int p = kKnobParam[k];
      param_target[p] = v;
      owner_mask &= (uint8_t)~(1u << p);  // physical control reclaims
      state_dirty = true;
      if (!startup) {
        UsbSend(buf, sl_fmt_knob(buf, sizeof(buf), k, v));
      }
    }
  }

  for (int t = 0; t < 3; ++t) {
    Hothouse::ToggleswitchPosition pos =
        hw.GetToggleswitchPosition((Hothouse::Toggleswitch)t);
    if (startup || pos != toggle_last[t]) {
      toggle_last[t] = pos;
      ApplyToggle(t, pos);
      state_dirty = true;
      if (!startup) {
        UsbSend(buf, sl_fmt_toggle(buf, sizeof(buf), t, (int)pos));
      }
    }
  }
}

static void ApplyUsbMessage(const sl_msg_t& m) {
  switch (m.type) {
    case SL_MSG_SET_PARAM:
      param_target[m.u.set_param.param] = m.u.set_param.value;
      owner_mask |= (uint8_t)(1u << m.u.set_param.param);
      // Web takeover: re-arm knob reclaim from its current position
      for (int k = 0; k < Hothouse::KNOB_LAST; ++k) {
        if (kKnobParam[k] == m.u.set_param.param) {
          knob_last[k] = hw.GetKnobValue((Hothouse::Knob)k);
        }
      }
      state_dirty = true;
      break;
    case SL_MSG_SET_ENABLE:
      effect_on[m.u.set_enable.effect] = m.u.set_enable.on != 0;
      state_dirty = true;
      break;
    case SL_MSG_SET_BYPASS:
      bypass = m.u.set_bypass.on != 0;
      state_dirty = true;
      break;
    case SL_MSG_TAP:
      HandleTap();
      state_dirty = true;
      break;
    case SL_MSG_GET_STATE: {
      // Replay current physical positions too, so a freshly connected
      // bridge/browser can populate its hardware mirror before anything moves
      char buf[SL_MAX_LINE];
      for (int k = 0; k < Hothouse::KNOB_LAST; ++k) {
        UsbSend(buf, sl_fmt_knob(buf, sizeof(buf), k, knob_last[k]));
      }
      for (int t = 0; t < 3; ++t) {
        UsbSend(buf, sl_fmt_toggle(buf, sizeof(buf), t, (int)toggle_last[t]));
      }
      SendStateLine();
      break;
    }
    case SL_MSG_GET_VERSION: {
      char buf[SL_MAX_LINE];
      UsbSend(buf, sl_fmt_version(buf, sizeof(buf), kFwVersion));
      break;
    }
    default:
      break;
  }
}

static void ProcessUsbInput() {
  static sl_line_asm_t line_asm;
  char line[SL_MAX_LINE];
  sl_msg_t msg;

  while (rx_tail != rx_head) {
    char c = (char)rx_buf[rx_tail];
    rx_tail = (rx_tail + 1) & (kRxBufSize - 1);
    if (sl_line_feed(&line_asm, c, line) && sl_parse_line(line, &msg)) {
      ApplyUsbMessage(msg);
    }
  }
}

static void DrainFootswitchEvents() {
  char buf[SL_MAX_LINE];
  while (fs_tail != fs_head) {
    uint8_t packed = fs_queue[fs_tail];
    fs_tail = (fs_tail + 1) & (kFsQueueSize - 1);
    UsbSend(buf, sl_fmt_footswitch(buf, sizeof(buf), packed >> 4, packed & 0xF));
    state_dirty = true;
  }
}

int main() {
  hw.Init();
  hw.SetAudioBlockSize(48);
  hw.SetAudioSampleRate(SaiHandle::Config::SampleRate::SAI_48KHZ);
  sample_rate = hw.AudioSampleRate();

  for (int p = 0; p < SL_PARAM_COUNT; ++p) param_target[p] = 0.5f;
  param_target[SL_P_DL_FEEDBACK] = 0.4f;  // web-only param default

  overdrive.Init();
  tremolo.Init(sample_rate);
  delay_line.Init();

  led_bypass.Init(hw.seed.GetPin(Hothouse::LED_1), false);
  led_tempo.Init(hw.seed.GetPin(Hothouse::LED_2), false);

  hw.RegisterFootswitchCallbacks(&fs_callbacks);

  hw.seed.usb_handle.Init(UsbHandle::FS_INTERNAL);
  System::Delay(250);  // allow enumeration before setting the callback
  hw.seed.usb_handle.SetReceiveCallback(UsbReceiveCallback,
                                        UsbHandle::FS_INTERNAL);

  hw.StartAdc();
  hw.StartAudio(AudioCallback);

  // Let the first ADC conversions land, then adopt physical positions
  System::Delay(20);
  ScanPhysicalControls(true);

  uint32_t last_state_ms = 0;
  constexpr uint32_t kStateMinIntervalMs = 33;   // <= 30 Hz on change
  constexpr uint32_t kHeartbeatMs = 1000;

  while (true) {
    hw.DelayMs(10);
    uint32_t now = System::GetNow();

    ProcessUsbInput();
    ScanPhysicalControls(false);
    DrainFootswitchEvents();

    if ((state_dirty && now - last_state_ms >= kStateMinIntervalMs) ||
        now - last_state_ms >= kHeartbeatMs) {
      SendStateLine();
      state_dirty = false;
      last_state_ms = now;
    }

    led_bypass.Set(bypass ? 0.0f : 1.0f);
    led_bypass.Update();

    // Tempo LED: blink at the delay rate while the delay is enabled
    if (effect_on[SL_EFFECT_DL] && !bypass) {
      float period_ms = kDelayMinMs + param_target[SL_P_DL_TIME] *
                                          (kDelayMaxMs - kDelayMinMs);
      led_tempo.Set((now % (uint32_t)period_ms) < 60 ? 1.0f : 0.0f);
    } else {
      led_tempo.Set(0.0f);
    }
    led_tempo.Update();

    hw.CheckResetToBootloader();
  }
  return 0;
}
