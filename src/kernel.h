//
// kernel.h
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//     https://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.
//
// Modifications Copyright (C) 2026 aminch <https://github.com/aminch>
// Modified for BMA800XL from BMC64's src/kernel.h: parts of the class (the
// USB handlers, Run and the Circle device members) come from it and
// viceapp.h; the rest is BMA800XL's.
//
// Modified for BMCoco.
//
// The Circle kernel for BMCoco: brings up the hardware, then runs the
// XRoar emulator on core 1 while core 0 services USB. The Pi Zero has
// one core: the emulator runs on it, and USB is serviced by a task between
// frames (as in BMC64's Pi Zero build).
//

#ifndef BMCOCO_KERNEL_H_
#define BMCOCO_KERNEL_H_

#include <SDCard/emmc.h>
#include <circle/actled.h>
#include <circle/cputhrottle.h>
#include <circle/devicenameservice.h>
#include <circle/exceptionhandler.h>
#include <circle/gpiomanager.h>
#include <circle/gpiopin.h>
#include <circle/input/console.h>
#include <circle/input/mouse.h>
#include <circle/interrupt.h>
#include <circle/koptions.h>
#include <circle/logger.h>
#include <circle/memory.h>
#include <circle/multicore.h>
#include <circle/nulldevice.h>
#include <circle/sched/scheduler.h>
#include <circle/sched/task.h>
#include <circle/serial.h>
#include <circle/spinlock.h>
#include <circle/timer.h>
#include <circle/types.h>
#include <circle/usb/usbgamepad.h>
#include <circle/usb/usbhcidevice.h>
#include <circle/usb/usbkeyboard.h>
#include <fatfs/ff.h>

#include "host.h"
#include "logging.h"
#include "options.h"

// The Pi 2 and 3 show the picture and play sound through the VideoCore
// (dispmanx and VCHIQ, from BMC64); the Pi 4 and 5 through Circle's
// framebuffer and HDMI sound drivers (src/av/).
#if RASPPI >= 4
#include "av/sound.h"
#include "av/video.h"
#include "v3d/crt.h"
#else
#include <vc4/vchiq/vchiqdevice.h>

#include "fbl.h"
#include "vchiqsound.h"
#endif

#define MAX_KEYBOARDS 4

enum TShutdownMode { ShutdownNone, ShutdownHalt, ShutdownReboot };

#ifdef ARM_ALLOW_MULTI_CORE
// Runs the emulator on core 1. Cores 2 and 3 are left idle.
class CEmulatorCore : public CMultiCoreSupport {
public:
  CEmulatorCore(CMemorySystem *pMemorySystem);
  void Run(unsigned nCore) override;
  void Launch(void);

private:
  volatile bool m_bLaunch;
};
#else
// One core: looks after USB devices coming and going, run by the scheduler
// whenever the emulator yields (once a frame).
// Based on BMC64's USBPlugAndPlayTask (src/kernel.cpp).
class CUSBPlugAndPlayTask : public CTask {
public:
  CUSBPlugAndPlayTask(void) { SetName("usbpnp"); }
  void Run(void) override;
};
#endif

class CKernel {
public:
  CKernel(void);
  ~CKernel(void);

  bool Initialize(void);
  TShutdownMode Run(void);

  // Called (through host.h) from the emulator on core 1.
  int VideoInit(int width, int height, uint16_t **pixels, int *pitch);
  void DisplaySize(int *width, int *height);
  bool DisplayMatchRate(double fps);
  bool DisplayResolutionChoice(void);
  void VideoSetView(int x, int y, int w, int h, double aspect);
  void VideoPresent(int wait_vsync);
  // Circle's tasks' turn each frame (task_time_us).
  void RunTasks(void);
  unsigned SoundOpen(unsigned freq, int channels, unsigned latency_frames);
  void SoundClose(void);
  unsigned SoundFreeFrames(void);
  void SoundWrite(const int16_t *samples, unsigned frames);
  int KeyEvent(int *usage, int *pressed);
  int KeyDown(int usage);
  unsigned KeyModifiers(void);
  int PadState(int pad);
  int PadAxis(int pad, int axis);
  int MouseRead(int *dx, int *dy, int *buttons);
  unsigned USBStick(int n) const {
    return n >= 0 && n < HOST_USB_STICKS ? m_USBStick[n] : 0;
  }
  int GpioJoystick(int port);
  double Time(void);
  void Reboot(void);
  void PowerOff(void);
  bool SetLogDestination(int destination);
  int GetLogDestination(void) const { return mLog.GetDestination(); }
  // Core 1: writes queued log text to the log file.
  void DrainLog(void) { mLog.Drain(); }

  static CKernel *Get(void) { return s_pThis; }

private:
  static void KeyStatusHandlerRaw(unsigned char ucModifiers,
                                  const unsigned char RawKeys[6], void *pArg);
  static void KeyboardRemovedHandler(CDevice *pDevice, void *pContext);
  static void GamePadStatusHandler(unsigned nDeviceIndex,
                                   const TGamePadState *pState);
  static void GamePadRemovedHandler(CDevice *pDevice, void *pContext);
  static void MouseStatusHandler(unsigned nButtons, int nDisplacementX,
                                 int nDisplacementY, int nWheelMove);
  static void MouseRemovedHandler(CDevice *pDevice, void *pContext);
  static void USBStickRemovedHandler(CDevice *pDevice, void *pContext);

public:
  // Core 0, task level: sets up USB devices that were plugged in.
  void UpdateUSBPlugAndPlay(void);

private:
  void SetupUSBKeyboards(void);
  void SetupUSBGamePads(void);
  void SetupUSBMouse(void);
  void SetupUSBSticks(void);
  void SetupGPIOJoysticks(void);
  void PushKeyEvent(int usage, int pressed);
  void UpdateMergedKeys(void);

private:
  // Order matters: members are constructed in this order.
  CActLED mActLED;
  CKernelOptions mKernelOptions;
  Options mOptions;
  CDeviceNameService mDeviceNameService;
  CNullDevice mNullDevice;
  CExceptionHandler mExceptionHandler;
  CInterruptSystem mInterrupt;
  CSerialDevice mSerial;
  // The logger and stdio write here; it passes it on to mSerial, a file or
  // nowhere.
  CLogDevice mLog;
  CTimer mTimer;
  CLogger mLogger;
  // Without an operating system asking for more, the firmware leaves the
  // ARM at its lowest clock (600 MHz on a Pi 3 B+, not 1.4 GHz; 1.5 GHz,
  // not 2.4, on a Pi 5); this sets the highest when it is constructed,
  // before the SD card and Wi-Fi take their clocks. The firmware still
  // slows it down if the chip gets too hot. (Update() is never called: it
  // would slow it down at 60 C.)
  CCPUThrottle mCPUThrottle;
  CScheduler mScheduler;
  CGPIOManager mGPIOManager;
#if RASPPI <= 3
  CVCHIQDevice mVCHIQ;
#endif
  CEMMCDevice mEMMC;
  FATFS mFileSystem;
  // The USB sticks (umsd1..umsd3) as the FatFs volumes "USB:", "USB2:" and
  // "USB3:". Mounted once at boot without reading them; FatFs reads a stick
  // in when it is first used, and again after it has been pulled out or
  // swapped (Circle's addon/fatfs/diskio.cpp drops a removed device).
  FATFS mUSBFileSystem[HOST_USB_STICKS];
  CUSBHCIDevice mUSBHCI;
  CConsole mConsole;
#ifdef ARM_ALLOW_MULTI_CORE
  CEmulatorCore mEmulatorCore;
#endif

#if RASPPI >= 4
  Pi4Video mVideo;
  Pi4Sound mPi4Sound;
  v3d::Gpu mGpu;
  v3d::Renderer mRenderer;
  v3d::Crt mCrt;
#else
  FrameBufferLayer mFrameBuffer;
  VchiqSound *mSound;
  int mSoundChannels;
  int mVolume;
  TVCHIQSoundDestination mAudioOut;
#endif

  // Keyboards. Each reports its own set of pressed keys; the emulator sees
  // the union of all of them.
  CUSBKeyboardDevice *m_pKeyboard[MAX_KEYBOARDS];
  unsigned m_KeyboardIndex[MAX_KEYBOARDS];
  unsigned char m_KeyboardModifiers[MAX_KEYBOARDS];
  unsigned char m_KeyboardKeys[MAX_KEYBOARDS][6];
  unsigned char m_KeyDown[256];
  unsigned char m_MergedModifiers;

  // Keyboard events from the USB interrupt (core 0) to the emulator (core 1).
  // Single producer, single consumer.
  enum { KEY_QUEUE_SIZE = 128 };
  volatile unsigned m_KeyQueueHead;
  volatile unsigned m_KeyQueueTail;
  unsigned short m_KeyQueue[KEY_QUEUE_SIZE];

  CUSBGamePadDevice *m_pGamePad[HOST_PADS];
  volatile int m_PadState[HOST_PADS];
  // Left analog stick, 0..65535 per axis, or -1 without one.
  volatile int m_PadAnalog[HOST_PADS][2];
  // Axes the direction is read from on pads Circle doesn't know.
  int m_PadAxisX[HOST_PADS];
  int m_PadAxisY[HOST_PADS];

  // The mouse (all USB mice are "mouse1"). The USB interrupt adds up how
  // far it moves; the emulator takes the sums.
  CMouseDevice *m_pMouse;
  volatile int m_MouseDx;
  volatile int m_MouseDy;
  volatile int m_MouseButtons;

  // The USB sticks plugged in, set on core 0 and read by the emulator on
  // core 1 (host_usb_stick()): each one's number, or 0 when there is none.
  CDevice *m_pUSBStick[HOST_USB_STICKS];
  unsigned m_USBStickIndex[HOST_USB_STICKS];
  volatile unsigned m_USBStick[HOST_USB_STICKS];
  unsigned m_USBSticks;  // sticks plugged in since boot

  bool m_bGPIOJoysticks;
  CGPIOPin *m_pJoyPins[2][5];

  CSpinLock m_Lock;

  static CKernel *s_pThis;
  // Until the emulator is launched only core 0 runs, and may write the log
  // file itself.
  bool mStarting = true;
  static void PanicHandler(void);
  friend void FlushStartupLog(void);
};

#endif
