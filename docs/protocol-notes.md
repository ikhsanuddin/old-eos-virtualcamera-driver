# Canon EOS PTP protocol notes (EOS 550D)

Facts gathered from libgphoto2 (camlibs/ptp2: ptp.h, ptp.c, ptp-pack.c, library.c, config.c; LGPL-2.1+).
Only protocol facts (codes, byte layouts, value tables) are recorded here; no libgphoto2 code is copied.
All multi-byte values are little-endian.

## Transport
Windows binds the 550D (USB VID 04A9 / PID 31EA) to the in-box WPD MTP driver (wpdmtp.inf).
Vendor PTP operations are sent with WPD MTP extension commands:
- WPD_COMMAND_MTP_EXT_EXECUTE_COMMAND_WITHOUT_DATA_PHASE
- WPD_COMMAND_MTP_EXT_EXECUTE_COMMAND_WITH_DATA_TO_READ  + WPD_COMMAND_MTP_EXT_READ_DATA  + WPD_COMMAND_MTP_EXT_END_DATA_TRANSFER
- WPD_COMMAND_MTP_EXT_EXECUTE_COMMAND_WITH_DATA_TO_WRITE + WPD_COMMAND_MTP_EXT_WRITE_DATA + WPD_COMMAND_MTP_EXT_END_DATA_TRANSFER

## Standard PTP
| Name | Code |
|---|---|
| GetDeviceInfo | 0x1001 |
| OpenSession / CloseSession | 0x1002 / 0x1003 |
| GetDevicePropDesc / GetDevicePropValue / SetDevicePropValue | 0x1014 / 0x1015 / 0x1016 |

Response codes: OK 0x2001, GeneralError 0x2002, SessionNotOpen 0x2003, OperationNotSupported 0x2005,
ParameterNotSupported 0x2006, DevicePropNotSupported 0x200A, DeviceBusy 0x2019, InvalidDevicePropFormat 0x201B,
InvalidDevicePropValue 0x201C, SessionAlreadyOpened 0x201E.
Canon: UnknownCommand 0xA001, OperationRefused 0xA005, LensCoverClosed 0xA006, LowBattery 0xA101,
ObjectNotReady 0xA102 (= "live view frame not ready yet"), CannotMakeObject 0xA104.

## Canon EOS operations used
| Op | Code | Params | Data |
|---|---|---|---|
| RemoteRelease | 0x910F | 0 | none; resp Param1: 0 ok, 1 no focus, 3 mirror up, 7 card full, 8 card RO |
| SetDevicePropValueEx | 0x9110 | 0 | OUT: [u32 size][u32 propcode][value] |
| GetRemoteMode | 0x9113 | 0 | |
| SetRemoteMode | 0x9114 | 1 (1 = on for non-EOS-M bodies, 0 = off) | none |
| SetEventMode | 0x9115 | 1 (1 = on, 0 = off) | none |
| GetEvent | 0x9116 | 0 | IN: event records |
| TransferComplete | 0x9117 | 1 (handle) | |
| PCHDDCapacity | 0x911A | 3 (0x0fffffff, 0x1000, 1) | |
| SetUILock / ResetUILock | 0x911B / 0x911C | 0 | |
| KeepDeviceOn | 0x911D | 0 | (prevents auto power off) |
| RequestDevicePropValue | 0x9127 | 1 (propcode) | |
| RemoteReleaseOn | 0x9128 | 2 (1 = half press, 2 = full press, 3 = full press in one go; then 0 = with AF, 1 = without AF) | |
| RemoteReleaseOff | 0x9129 | 1 (same value as the press) | |
| PopupBuiltinFlash | 0x9131 | 0 | (works with no params on the 550D) |
| InitiateViewfinder / TerminateViewfinder | 0x9151 / 0x9152 | 0 | (newer bodies; 550D uses EVFOutputDevice) |
| GetViewFinderData | 0x9153 | 3 (0x00200000, 0, 0) | IN: LV records |
| DoAf | 0x9154 | 0 | |
| DriveLens | 0x9155 | 1: 0x1..0x3 near (small..large), 0x8001..0x8003 far | |
| DepthOfFieldPreview | 0x9156 | 1 | |
| ClickWB | 0x9157 | 2 (x, y) | |
| Zoom (LV magnify) | 0x9158 | 1 (1 = x1, 5 = x5, 10 = x10; not verified) | |
| ZoomPosition | 0x9159 | 2 (x, y) | |
| SetLiveAfFrame | 0x915A | ? | |
| AfCancel | 0x9160 | 0 | |
| GetDeviceInfoEx | 0x9108 | 0 | IN |
| GetObject | 0x9104 | 1 (handle) | IN: file contents |

## GetEvent (0x9116) data
Sequence of records: `[u32 size (incl. header)][u32 code][payload...]`, advance by size.
List ends with record size 8, code 0. Stop on size < 8 or size beyond buffer.
Drain by calling GetEvent repeatedly until a reply has zero records.

| Event | Code | Payload |
|---|---|---|
| PropValueChanged | 0xC189 | +8 u32 propcode, +12 value (type from per-property table, see below; strings = NUL-terminated ASCII) |
| AvailListChanged | 0xC18A | +8 u32 propcode, +12 u32 listType (only 3 decoded), +16 u32 count, +20 count elements, EACH 4 BYTES, value in low bytes |
| CameraStatusChanged | 0xC18B | +8 u32 status (1 = busy) |
| ObjectAddedEx | 0xC181 | +8 handle, +12 storage, +16 u16 format, +28 u32 size, +32 parent, +40 name |
| RequestObjectTransfer | 0xC186 | +8 handle, +12 u16 format, +20 u32 size, +28 name |
| ObjectRemoved | 0xC182 | +8 handle |
| WillSoonShutdown | 0xC18D | |

AvailList element type comes from the property's own data type, so a list is only usable after the property's value was seen.

## Property data types (per libgphoto2 table)
- u16: Aperture D101, ShutterSpeed D102, ISOSpeed D103, ColorSpace D10F, BatteryPower D111, DriveMode D106, AEB D1D9, BracketMode D11D, QuickReviewTime D1A9, EVFMode D1B1, EVFRecordStatus D1B8, HighISONoiseReduction D178, AutoExposureMode D105, AEModeDial D138
- u8: PictureStyle D110, WhiteBalance D109, MeteringMode D107, ExpCompensation D104 (two's complement)
- u32: ColorTemperature D10A, CaptureDestination D11C, AvailableShots D11B, EVFOutputDevice D1B0, FocusMode D108, LvAfSystem D1BA, EVFWBMode D1B4, EVFColorTemp D1B6, EVFSharpness D1B3, DepthOfFieldPreview D1B2, MirrorLockupState D1BF, LensStatus D1A8, TempStatus D1AB, ShutterCounter D1AC, ModelID D116, LensID D1DD, StroboFiring D1DC, BuiltinStroboMode D1C6, FlashChargingState D1C0, AloMode D1C1, ExposureSimMode D1B7, CameraTime D113
- i32: AutoPowerOff D114, WhiteBalanceAdjustA D10B, WhiteBalanceAdjustB D10C
- string: Owner D115, Artist D1D0, Copyright D1D1, SerialNumber D1AF, LensName D1D8, CameraNickname D125
- ImageFormat D120..D123: variable struct (n, then n x {0x10, type 1=JPG 6=RAW, size, compression}) packed into u16 hi/lo bytes
- CustomFunc1..11: 4-byte size prefix then u8

## SetDevicePropValueEx (0x9110) payload
Integers (8/16/32-bit): 12 bytes `[u32 12][u32 propcode][u32 value-in-low-bytes]`.
Strings: `[u32 strlen+1+8][u32 propcode][ASCII...\0]`.
Examples: EVFOutputDevice=2 -> `0C000000 B0D10000 02000000`; EVFMode=1 -> `0C000000 B1D10000 01000000`.

## Session / live view sequence (non-EOS-M body)
Init: SetRemoteMode(1) -> SetEventMode(1) -> drain GetEvent -> (RequestDevicePropValue Owner/Artist/Copyright/SerialNumber)
-> drain GetEvent, retry up to 10 x 50 ms until EVFOutputDevice has appeared.
Live view on: EVFMode(D1B1)=1 if not 1 (DeviceBusy tolerated); EVFOutputDevice(D1B0) |= 2 (bitmask: 1 TFT, 2 PC); KeepDeviceOn.
Frame loop: drain GetEvent once; GetViewFinderData(0x00200000,0,0); on 0xA102 or 0x2019 back off (try*5 ms, up to 3 s).
Live view off: restore EVFOutputDevice to previous value (usually 0 or 1); AfCancel.
Teardown: SetRemoteMode(0), SetEventMode(0).

## GetViewFinderData (0x9153) data
Sequence of records `[u32 len (incl. 8-byte header)][u32 type][payload]`.
- type 1 or 11: JPEG = bytes [8, len)  (type 9 = movie-mode frame)
- type 5: zoom position: +8 u32 x, +12 u32 y
- type 8: AF frames: +8 u32 count, per frame 2 unknown u32 then x, y, w, h (u32 each); first frame at +20..+32
- type 17: histogram 4096 bytes (planar Y,R,G,B x 256 x u32)
550D LV JPEG is 1056 x 704.

## Capture to PC
No card needed. What the app does:
1. AfCancel, in case a live view AF is still running (it keeps the camera busy until it ends).
2. Set CaptureDestination (D11C) to 4 (PC; 1 is the card). Retry on DeviceBusy.
3. PCHDDCapacity(0x0fffffff, 0x1000, 1) to tell the camera the PC has room.
4. RemoteRelease. If Param1 comes back 1 (no focus), RemoteReleaseOn(3, 1) then RemoteReleaseOff(3) shoots without AF.
5. Poll GetEvent for ObjectAddedEx (0xC181) or RequestObjectTransfer (0xC186). With RAW+JPEG the two objects arrive close together.
6. GetObject each handle, then TransferComplete.
7. Put CaptureDestination back.

## Value tables
### Aperture (u16, D101)
0x08 f/1, 0x0B 1.1, 0x0C 1.2, 0x0D 1.2(1/3), 0x10 1.4, 0x13 1.6, 0x14 1.8, 0x15 1.8(1/3), 0x18 2, 0x1B 2.2, 0x1C 2.5, 0x1D 2.5(1/3),
0x20 2.8, 0x23 3.2, 0x24 3.5, 0x25 3.5(1/3), 0x28 4, 0x2B 4.5(1/3), 0x2C 4.5, 0x2D 5, 0x30 5.6, 0x33 6.3, 0x34 6.7, 0x35 7.1,
0x38 8, 0x3B 9, 0x3C 9.5, 0x3D 10, 0x40 11, 0x43 13(1/3), 0x44 13, 0x45 14, 0x48 16, 0x4B 18, 0x4C 19, 0x4D 20, 0x50 22,
0x53 25, 0x54 27, 0x55 29, 0x58 32, 0x5B 36, 0x5C 38, 0x5D 40, 0x60 45, 0x63 51, 0x64 54, 0x65 57, 0x68 64, 0x6B 72, 0x6C 76,
0x6D 81, 0x70 91; 0x00 implicit auto, 0xFFFF/0xB0 auto.

### Shutter speed (u16, D102)
0x00 auto, 0x04/0x0C bulb, 0x10 30", 0x13 25", 0x14 20"(1/3), 0x15 20", 0x18 15", 0x1B 13", 0x1C 10", 0x1D 10"(1/3), 0x20 8",
0x23 6"(1/3), 0x24 6", 0x25 5", 0x28 4", 0x2B 3.2", 0x2C 3", 0x2D 2.5", 0x30 2", 0x33 1.6", 0x34 1.5", 0x35 1.3", 0x38 1",
0x3B 0.8", 0x3C 0.7", 0x3D 0.6", 0x40 0.5", 0x43 0.4", 0x44 0.3", 0x45 0.3"(1/3), 0x48 1/4, 0x4B 1/5, 0x4C 1/6, 0x4D 1/6(1/3),
0x50 1/8, 0x53 1/10(1/3), 0x54 1/10, 0x55 1/13, 0x58 1/15, 0x5B 1/20(1/3), 0x5C 1/20, 0x5D 1/25, 0x60 1/30, 0x63 1/40,
0x64 1/45, 0x65 1/50, 0x68 1/60, 0x6B 1/80, 0x6C 1/90, 0x6D 1/100, 0x70 1/125, 0x73 1/160, 0x74 1/180, 0x75 1/200,
0x78 1/250, 0x7B 1/320, 0x7C 1/350, 0x7D 1/400, 0x80 1/500, 0x83 1/640, 0x84 1/750, 0x85 1/800, 0x88 1/1000, 0x8B 1/1250,
0x8C 1/1500, 0x8D 1/1600, 0x90 1/2000, 0x93 1/2500, 0x94 1/3000, 0x95 1/3200, 0x98 1/4000, 0x9B 1/5000, 0x9C 1/6000,
0x9D 1/6400, 0xA0 1/8000, 0xA8 1/16000.

### ISO (u16, D103)
0x00 Auto, 0x01 Auto ISO, 0x28 6, 0x30 12, 0x38 25, 0x40 50, 0x43 64, 0x45 80, 0x48 100, 0x4B 125, 0x4D 160, 0x50 200, 0x53 250,
0x55 320, 0x58 400, 0x5B 500, 0x5D 640, 0x60 800, 0x63 1000, 0x65 1250, 0x68 1600, 0x6B 2000, 0x6D 2500, 0x70 3200, 0x73 4000,
0x75 5000, 0x78 6400, 0x7B 8000, 0x7D 10000, 0x80 12800, 0x83 16000, 0x85 20000, 0x88 25600, 0xFFFF factory default.

### Exposure compensation (u8 two's complement, D104)
value / 8 = stops, with thirds encoded as +3/+5 (0x03 +0.3, 0x04 +0.5, 0x05 +0.6, 0x08 +1, 0x0B +1.3, 0x0C +1.5, 0x0D +1.6,
0x10 +2 ... 0x28 +5; negatives mirror: 0xFD -0.3, 0xFC -0.5, 0xFB -0.6, 0xF8 -1, 0xF5 -1.3 ... 0xD8 -5).

### White balance (u8, D109)
0 Auto, 1 Daylight, 2 Cloudy, 3 Tungsten, 4 Fluorescent, 5 Flash, 6 Manual (custom), 8 Shadow, 9 Color temperature (uses D10A Kelvin),
10..12 PC-1..PC-3, 15/16/18/19 Manual 2..5, 20/21 PC-4/PC-5, 23 AWB White.

### Auto exposure mode (u16, D105; read-only on the 550D, set by the mode dial)
0 P, 1 Tv, 2 Av, 3 M, 4 Bulb, 5 A-DEP, 6 DEP, 7 Custom, 8 Lock, 9 Green (full auto), 10 Night portrait, 11 Sports, 12 Portrait,
13 Landscape, 14 Close-up, 15 Flash off, 19 Creative Auto, 20 Movie.

### Focus mode (u32, D108; read-only, from AF/MF switch + menu)
0 One Shot, 1 AI Servo, 2 AI Focus, 3 Manual.

### Metering (u8, D107)
0 Center-weighted, 1 Spot, 2 Average, 3 Evaluative, 4 Partial, 5 Center-weighted average.

### Drive mode (u16, D106)
0 Single, 1 Continuous, 0x10 Timer 10 s, 0x11 Timer 2 s, 0x07 Continuous timer.

### Picture style (u8, D110)
0x81 Standard, 0x82 Portrait, 0x83 Landscape, 0x84 Neutral, 0x85 Faithful, 0x86 Monochrome, 0x21..0x23 User defined 1..3.

### Flash firing (u32, D1DC, StroboFiring)
0 enable, 1 disable. This is the menu setting, so it also stops a flash that's already up from firing. 2 is accepted, but the 550D still fires in M mode.

### Live view AF method (u32, D1BA)
0 Quick, 1 Live, 2 Live face.

### EVFOutputDevice (u32, D1B0) bitmask
1 TFT (camera LCD), 2 PC, 4 mobile.

### Image format (u16, D120..D123) single-image codes
RAW 0x0C, mRAW 0x1C, sRAW 0x2C, L 0x03, M 0x13, S 0x23, cL 0x02, cM 0x12, cS 0x22. u16 = first << 8 | second (0xFF = none).
