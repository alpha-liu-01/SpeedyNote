# SpeedyNote Linux Build

### Preparation

- Ubuntu 26.04+ or another distribution with Qt 6.9 or newer (x86_64 or ARM64)
- CMake 3.16+
- Qt 6.9+ with Qt Quick, Qt Shader Tools and the private headers of Qt Gui and Qt Quick
- GCC or Clang compiler

---

### Dependencies

Install the required packages:

```bash
# Build essentials
sudo apt install build-essential cmake pkg-config

# Qt6
sudo apt install qt6-base-dev qt6-tools-dev qt6-svg-dev qt6-shadertools-dev qt6-base-private-dev qt6-declarative-dev qt6-declarative-private-dev libqt6concurrent6 libqt6xml6 libqt6network6


# PDF (MuPDF and dependencies)
sudo apt install libmupdf-dev libharfbuzz-dev libfreetype-dev libjpeg-dev libopenjp2-7-dev libgumbo-dev libmujs-dev
```

#### Dependency Summary

| Component       | Packages                                                                                | Purpose                            |
| --------------- | --------------------------------------------------------------------------------------- | ---------------------------------- |
| **Build tools** | `build-essential cmake pkg-config`                                                      | Compilation                        |
| **Qt6**         | `qt6-base-dev qt6-declarative-dev`, their `-private-dev` packages, `qt6-shadertools-dev qt6-svg-dev qt6-tools-dev` | UI, canvas on the GPU, translations |
| **MuPDF**       | `libmupdf-dev`                                                                          | PDF viewing and export             |
| **MuPDF deps**  | `libharfbuzz-dev libfreetype-dev libjpeg-dev libopenjp2-7-dev libgumbo-dev libmujs-dev` | MuPDF dependencies                 |

---

### Build

```bash
# Clone the repository
git clone https://github.com/alpha-liu-01/SpeedyNote.git
cd SpeedyNote

# Build SpeedyNote
./compile.sh

# Run
cd build && ./speedynote
```

#### Build Options

| Option                | Default | Description                 |
| --------------------- | ------- | --------------------------- |
| `ENABLE_DEBUG_OUTPUT` | OFF     | Enable verbose debug output |

Example with options:

```bash
cmake .. -DENABLE_DEBUG_OUTPUT=ON
```

---

### Reading handwriting

Handwriting is read by the app itself: a small neural network (PP-OCRv6 small, `resources/ocr/reader.bin`, 10.7 MB) that runs in [ncnn](../../thirdparty/ncnn/README.md). Both are part of the source and end up inside the program. Nothing is downloaded, neither for the build nor by the app, and there is nothing to switch on.

---

### Install (Optional)

```bash
./build-package.sh
sudo dpkg -i speedynote.deb
```

---

### Troubleshooting

#### MuPDF not found

**Message:** `⚠️ MuPDF not found - PDF export will be disabled`

**Fix:** Install MuPDF and its dependencies:

```bash
sudo apt install libmupdf-dev libharfbuzz-dev libfreetype-dev libjpeg-dev libopenjp2-7-dev libgumbo-dev libmujs-dev
```

#### Qt6 not found

**Error:** `Could not find a package configuration file provided by "Qt6"`

**Fix:** Install Qt6 development packages:

```bash
sudo apt install qt6-base-dev qt6-tools-dev
```

---

### Platform Notes

#### ARM64 (Raspberry Pi, Apple Silicon via Linux VM)

The build system automatically detects ARM64 and applies appropriate optimizations. Use the same commands as x86_64.

#### Fedora / RHEL-based

Package names differ slightly:

```bash
sudo dnf install cmake gcc-c++ qt6-qtbase-devel qt6-qttools-devel qt6-qtsvg-devel qt6-qtshadertools-devel qt6-qtbase-private-devel qt6-qtdeclarative-devel mupdf-devel harfbuzz-devel freetype-devel libjpeg-turbo-devel openjpeg2-devel gumbo-parser-devel mujs-devel
```

#### Arch Linux

```bash
sudo pacman -S cmake qt6-base qt6-tools qt6-svg qt6-shadertools qt6-declarative mupdf harfbuzz freetype2 libjpeg-turbo openjpeg2 gumbo-parser mujs
```

#### Alpine Linux and postmarketOS

```bash
sudo apk add build-base cmake abuild qt6-qtbase-dev qt6-qttools-dev qt6-qtsvg-dev qt6-qtshadertools-dev qt6-qtbase-private-dev qt6-qtdeclarative-dev mupdf-dev
```

---

### See Also

- [Windows Build Guide](SpeedyNote_Windows_Build_en.md)
- [macOS Build Guide](SpeedyNote_Darwin_Build_en.md)
- [Android Build Guide](ANDROID_BUILD_GUIDE.md)
