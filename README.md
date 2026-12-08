<div align="center">

<img src="pics/BannerUPSC.png" alt="F4R Upscaling" width="100%">

# F4R Upscaling

**Upscaling for Fallout 4 (DLSS · FSR 3.1.5 · XeSS) as an F4SE plugin.**

This is the combined development repo and builds `F4R_Upscaling.dll`, `DLSS.dll`, `FSR3.dll`, `XeSS.dll`.

<br>

[![Fallout 4](https://img.shields.io/badge/Fallout%204-OG%20%C2%B7%20NG%20%C2%B7%20AE-3a7d44?style=for-the-badge)](#requirements)
[![C++23](https://img.shields.io/badge/C%2B%2B-23-00599C?style=for-the-badge&logo=cplusplus&logoColor=white)](CMakeLists.txt)
[![License](https://img.shields.io/badge/license-GPL--3.0%20with%20exception-blue?style=for-the-badge)](https://www.gnu.org/licenses/gpl-3.0.html)

<sub>[Requirements](#requirements) · [Features](#features) · [Building](#building) · [License](#license)</sub>

</div>

---

## Requirements

| | |
|---|---|
| **Fallout 4** | OG & NG & AE |
| **[F4SE](https://f4se.silverlock.org/)** | Required. |
| **[Address Library for F4SE Plugins](https://www.nexusmods.com/fallout4/mods/47327)** | Required. |

## Features

| Method | Description |
|---|---|
| **DLSS** | DLSS Upscaling via the Streamline (RTX GPU). Replaces the vanilla TAA with a cleaner, sharper image and optional DLAA mode. |
| **FSR 3** | AMD FSR 3.1.5 Upscaling and Native AA with RCAS sharpness control. Works on any GPU, also usable as pure AA replacement without upscaling. |
| **XeSS** | Intel AI upscaling with DP4a fallback, so it runs on non-Intel GPUs too. Good middle ground between DLSS quality and FSR compatibility. |

---

## Building

Build (combined plugin):

```powershell
$env:VCPKG_ROOT = "C:\Program Files\Microsoft Visual Studio\18\Community\VC\vcpkg"
$env:COMMONLIB_FEATURE_UNITY_BUILD = "TRUE"
xmake f -y --f4r_variant=F4R_Upscaling
xmake build -y
```

DLSS standalone:

```powershell
xmake f -y --f4r_variant=DLSS
xmake build -y
```

FSR3 standalone:

```powershell
xmake f -y --f4r_variant=FSR3
xmake build -y
```

XeSS standalone:

```powershell
xmake f -y --f4r_variant=XeSS
xmake build -y
```

---

## License

Released under [GPL-3.0-or-later](LICENSE.md) WITH Modding Exception AND GPL-3.0 Linking Exception (with Corresponding Source).