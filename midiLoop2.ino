#include "MIDI.h"
#include <uClock.h>
#include "Mux.h"

#include "Switch.h"
#include "Knob.h"
#include "MIDITable.h"

#define KNOB_A A7
#define KNOB_B A6
#define KNOB_C A3

#define LED_PLAY 11
#define LED_REC 12

#define LED_TRACK_SELECT 2

#define LED_TRACK_PLAY 13

#define MUX_BUTTON_PLAY 4
#define MUX_BUTTON_CLEAR 5
#define MUX_BUTTON_SHIFT 6
#define MUX_BUTTON_REC 7

//We use Serial1 for Nano Every
MIDI_CREATE_INSTANCE(HardwareSerial, Serial1, MIDI);

#define MIDI_CHANNEL 1

#include "MidiOut.h"
#include "LooperEngine.h"
#include "DisplayManager.h"

MidiOut midiOut;
LooperEngine looper = LooperEngine(&midiOut);
DisplayManager displayManager;

Switch recSwitch = Switch(MUX_BUTTON_REC);
Switch shiftSwitch = Switch(MUX_BUTTON_SHIFT, true);
Switch clearSwitch = Switch(MUX_BUTTON_CLEAR, true);
Switch playSwitch = Switch(MUX_BUTTON_PLAY, true);

Switch channelSwitches[TRACK_COUNT] = { Switch(0), Switch(1), Switch(2), Switch(3) };

void setInternalTempo(byte bpm) {
  static byte current = 0;
  if (bpm == current)
    return;
  current = bpm;
  uClock.setTempo(bpm);
  looper.setTempo(bpm);
}

Knob knobA(
  KNOB_A,
  KnobState(Range(45, 240), [](byte v) {
    setInternalTempo(v);
  }),
  KnobState(Range(1, 8), [](byte v) {
    looper.setGlobalBarCount(v);
  }));

Knob knobB(
  KNOB_B,
  KnobState(Range(0, 50), [](byte v) {
    looper.setGroove(v);
  }),
  KnobState(Range(), [](byte v) {
    looper.setGlobalStepCount(v);
  }));

Knob knobC(
  KNOB_C,
  KnobState(Range(), [](byte v) {}),
  KnobState(Range(), [](byte v) {}));

enum UpdateStep : byte {
  kRecSwitch = 0,
  kOtherSwitches,
  kRecLed,
  kSelectedChannelSwitches,
  kSelectedChannelLeds,
  kKnobs,

  kUpdateStepCount
};

byte currentUpdateStep = 0;
byte counter = 0;
bool shiftState = false;
bool isMidiSynced = false;
bool isUClockPlaying = false;
volatile bool clockPending = false;

void setup() {
  delay(200);
  Serial.begin(9600);
  Serial1.begin(31250);  //MIDI baud rate

  uClock.setOutputPPQN(uClock.PPQN_24);
  uClock.setOnOutputPPQN(onUClockPPN);

  for (byte i = 0; i < TRACK_COUNT; i++) {
    pinMode(LED_TRACK_SELECT + i, OUTPUT);
    pinMode(LED_TRACK_PLAY + i, OUTPUT);
  }

  pinMode(LED_REC, OUTPUT);
  pinMode(LED_PLAY, OUTPUT);

  MIDI.setHandleNoteOn(midiHandleNoteOn);
  MIDI.setHandleNoteOff(midiHandleNoteOff);
  MIDI.setHandleControlChange(midiHandleControlChange);
  MIDI.setHandlePitchBend(midiHandlePitchBend);
  MIDI.setHandleStart(midiHandleStart);
  MIDI.setHandleStop(midiHandleStop);
  MIDI.setHandleClock(midiHandleClock);

  MIDI.turnThruOn();

  MIDI.begin(MIDI_CHANNEL_OMNI);  //check if there's no performance issues

  displayManager.init(&looper);

  uClock.init();
  setInternalTempo(120);
}

void looperTick() {
  looper.tick();
}

// One clock byte. Never waits: a full TX buffer would stall the timer ISR
// and the UART RX interrupt behind it.
void queueClockByte() {
  if (Serial1.availableForWrite() > 0) {
    Serial1.write(0xF8);
    clockPending = false;
  } else {
    clockPending = true;
  }
}

void sendDeferredClock() {
  if (!clockPending)
    return;
  noInterrupts();
  if (clockPending && Serial1.availableForWrite() > 0) {
    Serial1.write(0xF8);
    clockPending = false;
  }
  interrupts();
}

void serviceMidi() {
  while (MIDI.read()) {}
}

void onUClockPPN(uint32_t tick) {
  looperTick();
  if (!isMidiSynced)
    queueClockByte();
}

void midiHandleClock() {
  if (isMidiSynced) {
    looperTick();
  }
}

void midiHandleNoteOn(byte channel, byte note, byte velocity) {
  if (channel == MIDI_CHANNEL) {
    looper.playNoteOn(note, velocity);
  }
  if (channel == LOOPER_CHANNEL) {

    if (note >= SELECT_CHANNEL_NOTE && note < (SELECT_CHANNEL_NOTE + 4)) {
      byte channel = note - SELECT_CHANNEL_NOTE;
      looper.selectExclusiveTrack(channel);
    } else if (note >= MUTE_CHANNEL_NOTE && note < (MUTE_CHANNEL_NOTE + 4)) {
      byte channel = note - MUTE_CHANNEL_NOTE;
      looper.getTrackSettings(channel)->isMuted = (velocity > 0);

    } else if (note == ERASE_ALL_NOTE) {
      if (velocity > 0) {
        looper.clearAllTracks();
      }
    }
  }
}

void midiHandleNoteOff(byte channel, byte note, byte velocity) {
  if (channel == MIDI_CHANNEL) {
    looper.playNoteOn(note, 0);
  }
  if (channel == LOOPER_CHANNEL) {
    if (note >= MUTE_CHANNEL_NOTE && note < (MUTE_CHANNEL_NOTE + 4)) {
      byte channel = note - MUTE_CHANNEL_NOTE;
      looper.getTrackSettings(channel)->isMuted = false;
    }
  }
}

void midiHandleControlChange(byte channel, byte control, byte value) {
  if (channel == MIDI_CHANNEL) {
    if (control == 1) {  // modulation wheel ?
      //MIDI.sendControlChange(control, value, 5);
      looper.setModulationWheel(value);
    }
    //looper.controlChange(control, value);
  }
  if (channel == LOOPER_CHANNEL) {
    if (control == BAR_COUNT_CC) {
      looper.setGlobalBarCount(value);
    } else if (control == ARP_ONOFF_CC) {
      bool useArp = (value >= 64);
      looper.setTrackMode(useArp ? kArp : kSequence);
      //arpState.panic(); //Maybe it is safer
    } else if (control == SEQ_FILL_CC) {
      looper.fill();
    } else if (control == REC_ONOFF_CC) {
      bool rec = (value >= 64);
      looper.setIsRecording(rec);
    } else if (control >= MUTE_CHANNEL_CC && control < (MUTE_CHANNEL_CC + 4)) {
      byte channel = control - MUTE_CHANNEL_CC;
      looper.getTrackSettings(channel)->isMuted = (value > 64);
    } else if (control == COPY_CC) {
      looper.copy(value);
    } else if (control == PASTE_CC) {
      looper.paste(value);
    }
  }
}

void midiHandlePitchBend(byte channel, int bend) {
  if (channel == MIDI_CHANNEL) {
    //TODO : handle pitch bend
  }
}

void start() {
  if (!isMidiSynced) {
    Serial1.write(0xFA);
  }
  looper.setIsPlaying(true);
}

void stop() {
  looper.setIsPlaying(false);
  updatePlayLed();
  for (byte i = 0; i < 4; i++) {
    digitalWrite(LED_TRACK_PLAY + i, LOW);
  }
  if (!isMidiSynced) {
    Serial1.write(0xFC);
  }
}

void midiHandleStart() {
  if (isUClockPlaying) return;
  isMidiSynced = true;
  looper.setExternalClock(true);
  start();
}

void midiHandleStop() {
  if (isUClockPlaying) return;
  stop();
  isMidiSynced = false;
  looper.setExternalClock(false);
}

void handleKnobValues() {
  static byte knobIndex = 0;
  switch (knobIndex) {
    case 0: knobA.check(shiftState); break;
    case 1: knobB.check(shiftState); break;
    case 2: knobC.check(shiftState); break;
  }
  knobIndex++;
  if (knobIndex >= 3) knobIndex = 0;
}

void updatePlayLed() {
  Transport* transport = looper.getTransport();
  bool on = transport->getIsPlaying() && ((transport->getCurrentStep() % 4) == 0);
  static bool current = false;
  if (on == current)
    return;
  current = on;
  digitalWrite(LED_PLAY, on ? HIGH : LOW);
}

void updateRecLed() {
  Transport* transport = looper.getTransport();
  digitalWrite(LED_REC, transport->getRecordingState() ? HIGH : LOW);
}

void updateRecSwitch() {
  if (recSwitch.debounce()) {
    if (recSwitch.getState()) {
      looper.toggleIsRecording();
    }
  }
}

void updateSelectedChannelSwitches() {

  int selectedChannel = -1;
  for (byte i = 0; i < TRACK_COUNT; i++) {
    if (channelSwitches[i].debounce()) {
      if (channelSwitches[i].getState() == true) {
        if (shiftState) {
          switch (i) {
            case 0:
              looper.toggleTrackMode();
              break;
            case 1:
              looper.toggleMute();
              break;
            case 2:
              looper.copyPaste();
              break;
            case 3:
              looper.fill();
              break;
            default:
              break;
          }
        } else {
          selectedChannel = i;
        }
      }
    }
  }
  if (selectedChannel > -1) {
    looper.selectExclusiveTrack(selectedChannel);
  }
}


void updateOtherSwitches() {
  if (shiftSwitch.debounce()) {
    shiftState = shiftSwitch.getState();
  }
  if (clearSwitch.debounce()) {
    bool clearState = clearSwitch.getState();

    if (shiftState) {
      if (clearState) {
        looper.clearAll();
      }
    } else {
      looper.setEraserState(clearState);
    }
  }
  if (playSwitch.debounce()) {
    bool playState = playSwitch.getState();
    if (shiftState) {
      if (playState) {
        looper.resetTransport();
      }
    } else {
      if (playState) {
        Transport* transport = looper.getTransport();
        if (transport->getIsPlaying()) {
          uClock.stop();
          stop();
          isUClockPlaying = false;
        } else if (!isMidiSynced) {
          start();
          uClock.start();
          isUClockPlaying = true;
        }
      }
    }
  }
}

void updateSelectedChannelLeds() {
  byte currentTrack = looper.getCurrentExclusiveTrack();
  for (byte i = 0; i < TRACK_COUNT; i++) {
    digitalWrite(LED_TRACK_SELECT + i, currentTrack == i);
  }
}

void loop() {
  sendDeferredClock();
  serviceMidi();

  uClock.run();
  looper.loop();

  sendDeferredClock();
  serviceMidi();
  updatePlayLed();

  // A byte arrived while notes were going out. Parse it before the screen.
  if (Serial1.available())
    return;

  if (counter++ <= 60)
    return;
  counter = 0;

  switch (currentUpdateStep) {

    case kRecSwitch: updateRecSwitch(); break;

    case kOtherSwitches: updateOtherSwitches(); break;

    case kRecLed: updateRecLed(); break;

    case kSelectedChannelSwitches: updateSelectedChannelSwitches(); break;

    case kSelectedChannelLeds: updateSelectedChannelLeds(); break;

    case kKnobs: handleKnobValues(); break;

    default: break;
  }

  displayManager.update();

  if (currentUpdateStep == kUpdateStepCount) {
    currentUpdateStep = 0;
  } else {
    currentUpdateStep++;
  }
}
