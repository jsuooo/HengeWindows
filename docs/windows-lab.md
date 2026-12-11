# Henge Windows Lab — ARM64 bring-up

**실험적 개발 버전 / Windows 11 설치 및 부팅은 아직 실기 검증되지 않았습니다.**

원본: [Leviidev/Henge](https://github.com/Leviidev/Henge) (GPL-2.0-or-later).
기준 커밋: `7b557301195f130f900b1b4cd105c9ecf0fbc109`.
Windows, Apple ROM 및 Microsoft/Apple 설치 파일은 포함하지 않습니다.

## 목표

iPad Pro M4에서 Henge 자체 AArch64→AArch64 JIT와 MMU를 재사용해
Windows 11 ARM64를 구동하는 독립적인 범용 보드입니다.
x86-64 Windows 자체의 부팅을 지원하지 않으며 1~8개의 ARM64 vCPU 구성을 제공합니다.

## 기능 및 검증 상태

| 기능 | 상태 |
|---|---|
| ARM64 reset firmware 및 UART/PSCI 진단 | ARM64 JIT CI 및 iPad 실기 진단 통과 |
| GICv3, PL011, PL031, generic timer, PCIe ECAM | 기존 Henge 장치 재사용 및 연결 |
| FDT, fw_cfg DMA, RAMFB 설정 | 구현, 호스트 단위 테스트 |
| ACPI RSDP/XSDT/FADT/MADT/GTDT/MCFG/DSDT | 생성 및 fw_cfg 전달 구현, 체크섬/재배치 테스트 |
| UEFI CFI pflash 및 영구 변수 저장 | QEMU v10.2.0의 EDK2 번들 및 변수 저장; ARM64 Mac에서 GOP 800×600 초기화 확인 |
| 128 MiB~16 GiB 가상 RAM | Auto / Physical only / Disk-backed, 다음 부팅 시 적용 |
| 읽기 전용 ISO, sparse 시스템 디스크 | USB MSC DVD-ROM + PCIe NVMe, 프로토콜 단위 테스트 통과; 게스트 검증 필요 |
| Metal 화면 출력 | 재사용 공유 버퍼 + GPU 샘플링/확대, 15/30/60 fps 선택; 실기 테스트 필요 |
| USB 키보드 및 마우스 | 범용 xHCI HID 모델, 게스트 테스트 필요 |
| Windows ARM64 설치/부팅 | 펌웨어 기반 구현 진행, 실제 OS 부팅 미검증 |
| TPM 2.0 | libtpms 기반 소프트웨어 TPM, TIS FIFO 및 디스크별 NV 상태 보존; Windows 검증 필요 |
| Secure Boot | Debian AAVMF Secure Boot 펌웨어와 Microsoft-enrolled 변수; Windows 서명 검증 실기 테스트 필요 |
| 다중 vCPU | 1~8개, PSCI CPU_ON/OFF, FDT/MADT/GIC 토폴로지 |
| DirectX 10/11 가속 | VirtIO GPU + Neptune + DXMT/Metal, 서명된 ARM64X 드라이버 CD 제공; 프로토콜 테스트 통과, iPad/Windows 통합 미검증 |
| DirectX 12, 네트워크 | 미구현 |

펌웨어는 GOP/RAMFB로 표시합니다. Windows 3D 드라이버를 설치한 뒤에는
Direct3D 명령을 VirtIO GPU/Neptune으로 전달하고 DXMT가 Metal GPU에서 실행합니다.
일반 데스크톱의 GDI 복사에는 VirGL 보조 컨텍스트와 ANGLE Metal을 사용합니다.

## 가상 RAM과 디스크 기반 메모리

- **Auto**: 시작 시 호스트의 가용 메모리를 확인합니다. 여유가 부족하면
  게스트 RAM 전체를 임시 파일에 연속 매핑합니다. 단일 매핑이 거부되면 256 MiB 단위 매핑으로 재시도합니다. OS의 파일 페이지 캐시가
  자주 접근하는 페이지를 메모리에 보관하고, 필요에 따라 디스크로 내보낼 수 있습니다.
- **Physical only**: 익명 메모리를 사용하며 시작 시 여유가 부족하면 오류를 표시합니다.
- **Disk-backed**: 항상 파일 매핑을 사용합니다. VM 정지 시 매핑과 임시 파일을 해제합니다.
- Windows 시작 전에는 JIT 준비 단계가 macOS용으로 예약했던 미사용 주소 공간(최대 60 GiB)을 해제합니다.
  Windows는 기존 JIT 매핑을 직접 사용하므로 macOS의 일반 시작 경로에서 하던 해제를 별도로 수행해야 합니다.
  실행 중인 JIT의 RX/RW 매핑과 다른 런타임이 소유한 주소 범위는 해제하지 않습니다.
- `Cannot map ... disk-backed RAM ... errno 12`는 파일 매핑에 필요한 메모리 자원이나 가상 주소 공간을 확보하지 못한 오류입니다.
  파일을 작은 구간으로 나눠도 이 엔진에는 게스트 RAM 전체를 위한 연속 주소 범위가 필요합니다.
  화면의 **Extended address space**는 설치된 앱 서명의 실제 권한을 표시합니다.
  `Not in app signature`이면 우선 2048 MiB로 확인하세요. 8 GiB 이상은 서명 과정에서
  `com.apple.developer.kernel.extended-virtual-addressing` 권한이 보존된 빌드가 필요할 수 있습니다.
  저장 공간을 늘리는 것만으로 주소 공간 제한을 해결할 수는 없습니다.
- 파일 매핑 전에 가상 RAM 용량만큼 **실제 저장 공간을 예약**합니다. APFS에서는 `F_PREALLOCATE`,
  Linux에서는 `posix_fallocate`를 사용합니다. 공간 확보 실패는 부팅 오류로 표시하며,
  빈 sparse 파일만 만들어 쓰기 시점의 공간 부족에 의존하지 않습니다.
  가상 RAM 용량 + 1 GiB 이상의 여유 저장 공간이 필요하고, 별도의 Windows 시스템 디스크 공간도 필요합니다.
- 전용 작업 스레드가 250 ms마다 최대 16 MiB 구간의 변경 사항을 `MS_ASYNC`로 저장 요청합니다.
  앱 메모리 경고 시 다음 요청 구간을 256 MiB로 늘립니다. 페이지를 무효화하거나 버리지 않으며,
  실제 회수 시점과 메모리 상주량은 iPadOS가 결정합니다. 저장 공간은 RAM보다 느립니다.
- 메모리 준비와 펌웨어 읽기는 UI와 별도 작업에서 수행합니다. 준비 중에도 상태 확인과 Stop 요청을 처리하며,
  정지 시 RAM 작업 스레드를 종료한 뒤 매핑과 임시 파일을 해제합니다.
- 12GB iPad Pro M4에서는 우선 4~6 GiB Auto로 테스트하는 것이 좋습니다.
  8~16 GiB는 저장 공간과 iPadOS의 메모리 제한에 따라 더 느리거나 종료될 수 있습니다.
- 이 기능은 iPadOS의 앱 메모리 제한을 우회하지 않으며, 실행 중 RAM 크기를 바꾸거나
  익명 메모리를 자동으로 파일로 전환하는 방식은 아닙니다. 게스트 Windows의 페이지 파일과도 별개입니다.

## 화면 출력과 그래픽 가속 범위

- DirectX 경로의 렌더링과 셰이더 실행은 `Windows D3D11 → ARM64X WDDM/UMD → VirtIO GPU → Neptune → DXMT → Metal` 순서입니다.
  Windows 커널 드라이버와 UMD는 [UTM viogpu-wddm v0.6](https://github.com/utmapp/viogpu-wddm/releases/tag/v0.6)의 서명된 패키지를 재사용합니다.
  ARM64X 패키지는 ARM64 네이티브 및 에뮬레이션된 x64 프로그램을 위한 UMD를 포함합니다.
- GPU가 만든 Metal 텍스처는 유지된 참조로 렌더러에 전달해 CPU 프레임 복사 없이 표시합니다.
  GPU 리소스 삭제나 VM 정지 시에도 이미 제출한 Metal 작업이 사용하는 텍스처의 수명을 보존합니다.
  직접 내보내기가 불가능한 일반 화면 리소스에는 readback 경로를 사용합니다.
- 펌웨어/CPU 프레임버퍼는 매 프레임 `malloc → 복사 → texture.replace`를
  거치던 경로를 재사용하는 3개의 `MTLBuffer`와 버퍼 기반 텍스처로 바꿨습니다.
  게스트 화면에서 Metal 공유 메모리로 한 번만 복사하며 GPU 완료 전에는 해당 버퍼를 재사용하지 않습니다.
- 15/30/60 fps를 선택할 수 있고 기본값은 30 fps입니다. 저전력 모드에서는 최대 30 fps로 제한합니다.
  프레임률이 높을수록 CPU 복사와 GPU 표시 작업도 늘어납니다. 시작 로그에 실제 Metal 장치 이름을 기록합니다.
- 프레임버퍼 주소, 크기, 형식, 원본/대상 행 간격과 버퍼 범위를 검사합니다.
  캡처 도중 해상도가 바뀌거나 VM/장치가 잠겨 있으면 그 프레임을 건너뛰고 다음 프레임에서 재시도합니다.
- GPU 명령은 CPU 0의 호스트 스레드에서 처리해 EGL 컨텍스트가 여러 vCPU 스레드 사이를 이동하지 않게 합니다.
  이벤트 링의 fence는 렌더러 완료 콜백을 받은 뒤 VirtIO 응답을 반환합니다. 초기화/reset 때 오래된 응답을 새 큐에 쓰지 않습니다.
- 호스트 가시 GPU BAR는 64 GiB부터 시작하는 PCI 64비트 창 안에 배치합니다.
  4 GiB BAR는 주소 공간이며 즉시 할당하는 VRAM 용량이 아닙니다. GPU 리소스의 요청 크기 합계는 최대 2 GiB로 제한합니다.
  실제 Metal 메모리는 iPadOS 제한을 받으며 저장 공간 기반 게스트 RAM과 별개입니다.
- **iOS DXMT는 DirectX 12를 제공하지 않습니다.** 이 드라이버의 Direct3D 9 경로는 D3D9On12를 사용하므로 현재 구성에서는 지원 대상으로 삼지 않습니다.
  [UTM iOS DirectX 안내](https://docs.getutm.app/preferences/ios/)에도 DXMT의 DirectX 11 범위가 설명되어 있습니다.
  Henge의 실제 Windows 부팅, 드라이버 설치 및 3D 렌더링은 아직 iPad에서 검증하지 못했습니다.

### Windows에서 DirectX 사용 및 확인

1. 새 IPA를 빌드·설치하고 **DirectX 11 acceleration (experimental)**을 켭니다. 기본값은 켜짐입니다.
2. Windows 11 ARM64 설치를 마친 후 VM을 정지하고 **Attach DirectX driver CD**를 선택합니다.
3. **Boot Windows with driver CD**로 부팅합니다. Windows의 CD 드라이브에서 관리자 PowerShell을 열어 다음 명령을 실행합니다.

   ```powershell
   powershell -ExecutionPolicy Bypass -File .\Install-DirectX.ps1
   ```

4. Windows를 다시 시작합니다. 기존 VirtIO display-only 드라이버가 설치되어 있다면 먼저 제거해야 합니다.
5. CD의 `Verify-DirectX.exe`를 실행합니다. VirtIO 어댑터를 선택하고 하드웨어 D3D11 장치를 만든 뒤,
   실제 셰이더를 실행해 RGBA `(32, 191, 64, 255)` 픽셀을 읽어야 PASS입니다. 다른 GPU나 WARP로 성공을 대신하지 않습니다.
   `dxdiag`의 디스플레이 탭에서도 VirtIO 3D 어댑터와 Direct3D 가속을 확인합니다.

서명된 원본 드라이버의 INF/CAT/DLL은 수정하지 않습니다. 설치 스크립트는 Secure Boot나 test-signing 설정을 바꾸지 않습니다.
드라이버 CD에는 검증 도구의 소스도 포함됩니다. 로컬 Windows에서는 `tools/build_windows_directx_probe.ps1`로 도구를 빌드할 수 있습니다.
Mac에서 직접 빌드할 때 검증 EXE를 준비하지 않았다면 CD에는 소스와 `dxdiag` 안내가 포함됩니다. CI 빌드는 Windows 작업에서 EXE를 만들어 CD에 넣습니다.

## 빌드

Mac에서 원본 Henge와 동일하게 Xcode 27 이상, xcodegen, 빌드된 Husk 체크아웃이 필요합니다.
번들 ID는 `com.jsuooo.hengewindows`, URL scheme은 `hengewindowslab`입니다.
SideStore가 최종 서명 과정에서 bundle identifier를 바꿀 수 있습니다.

```sh
export HUSK="$HOME/Documents/Coding/Husk"
ios/scripts/fetch_deps.sh
tools/build_ios_restore.sh
bash ios/scripts/fetch_windows_firmware.sh
brew install autoconf automake libtool autoconf-archive pkg-config libtpms
bash ios/scripts/build_windows_tpm.sh
python3 -m venv build/directx-python
build/directx-python/bin/pip install -r ios/scripts/windows_directx_requirements.txt
build/directx-python/bin/python ios/scripts/fetch_windows_directx.py
make test-windows-platform test-windows-boot test-windows-memory test-windows-storage test-windows-tis test-windows-framebuffer test-windows-gpu test-windows-jit test-windows-tpm
make ios-lib
HENGE_ENTITLEMENTS=Henge/Henge.personal.entitlements ios/scripts/package_ipa.sh
```

`~/Desktop/HengeWindowsLab.ipa`가 생성됩니다. Mac이 없다면
[GitHub Actions](https://github.com/jsuooo/HengeWindows/actions)의
Build Henge Windows Lab IPA > Run workflow를 이용하세요.

DirectX 준비 스크립트는 고정 SHA-256을 확인한 UTM v5.0.9-2의 iOS 프레임워크 6개만 추출합니다.
QEMU 실행 엔진을 추가로 불러오지 않습니다. Neptune, DXMT, ANGLE, libepoxy와 Vulkan Loader의 고지 및 원본 소스 위치를 앱에 포함합니다.
실제 다운로드/출력 파일의 해시는 `ios/deps/windows-directx/manifest.json`에 기록합니다.

## 실기기 진단 및 펌웨어 부팅 테스트

1. SideStore로 빌드된 IPA를 설치합니다.
2. Enable JIT를 선택하고 StikDebug 또는 지원되는 Henge JIT 도우미로 활성화합니다.
3. RAM 512 MiB, 외부 펌웨어 및 디스크 없음 상태에서 Run hardware diagnostic을 누릅니다.
4. 목표 직렬 출력: `Henge ARM64 board: UART OK; PSCI shutdown`.
5. 성공하면 `CPU exit=7 halt=1`로 정지합니다.
6. QEMU v10.2.0의 공개 ArmVirtQemu EDK2와 변수 템플릿은 IPA에 포함되어 자동 선택됩니다.
   별도 raw ARM64 펌웨어를 선택할 수도 있습니다. Windows ISO는 펌웨어가 아닙니다.
   펌웨어 파일과 라이선스는 고정 Git blob 해시를 검사한 후 번들에 넣습니다.
7. 앱의 **Download Windows 11 ARM64**를 누르고 Microsoft 공식 페이지에서
   ARM64 및 원하는 언어를 선택하면 ISO 파일이 앱 내부에 저장되고 자동 연결됩니다.
   웹 페이지에서 링크 생성이 안 되면 새로 발급받은 공식 Microsoft ISO 직접 URL을
   입력할 수 있습니다. 다음 실행에서는 Attach downloaded Windows ISO를 선택할 수 있습니다.
   ISO 파일을 이미 가지고 있다면 기존 파일 선택 기능으로 연결하세요.
   실험적 Windows ARM64 ISO 또는 raw 설치 미디어를 읽기 전용으로 연결하고
   쓰기 가능한 sparse 시스템 디스크를 만들어 연결합니다.
8. **Start Windows installer** 버튼으로 실험적 부팅을 시작합니다. ISO를 연결한 상태에서 시스템 디스크가 없으면 자동 생성됩니다. UEFI 화면이 RAMFB를 설정하면 Metal 뷰에
   표시됩니다. 설치 미디어 인식이나 Windows 부팅 성공은 보장하지 않습니다.
   문제 발생 시 직렬 콘솔을 확인합니다.

ISO는 USB xHCI의 읽기 전용 DVD-ROM (SCSI BOT, 2048바이트 섹터)으로,
시스템 디스크는 PCIe NVMe (512바이트 섹터, 128 KiB 최대 전송)로 연결됩니다.
NVMe 및 USB MSC의 기본 명령과 DMA는 테스트했으나 Windows 드라이버의 실제 호환성은 미검증입니다.
32/64/128 GiB 시스템 디스크는 sparse raw 파일이며 기존 파일은 덮어쓰지 않습니다.
설치 종료 및 재부팅 시 ISO를 Clear하고 Boot system disk로 같은 파일을 다시 부팅합니다.
## 전체화면과 블루투스 입력

1. iPad의 설정 → Bluetooth에서 키보드와 마우스를 먼저 연결합니다. 실행 도중 연결하거나 해제해도 감지합니다.
2. Windows 실행 중 화면 옆의 **Full screen**을 누르면 설정과 콘솔을 숨기고 화면 비율을 유지한 전체화면으로 표시합니다.
   오른쪽 위 **Exit full screen**으로 돌아옵니다. 화면 전환은 Windows를 다시 시작하지 않습니다.
3. Windows 화면을 터치하면 키보드와 마우스 입력을 받습니다. 일반 키, Ctrl/Alt/Shift/Windows 키,
   마우스 상대 이동, 좌우/가운데 버튼과 세로 휠을 가상 USB HID 장치로 전달합니다.
   게스트 Windows에서 키보드 언어와 한/영 전환 키를 설정하세요.
4. **Ctrl+Alt+Esc**로 입력 캡처를 해제합니다. 화면을 다시 터치하면 입력을 받습니다.
   앱이 비활성화되거나 장치 연결이 끊기거나 화면이 전환되면 눌린 키와 버튼을 해제합니다.
5. 터치는 한 손가락 탭=왼쪽 클릭, 두 손가락 탭=오른쪽 클릭, 드래그=포인터 이동입니다.

전체화면에서는 iPadOS의 포인터 잠금을 요청합니다. iPad 창 모드에서 시스템 포인터가 별도로 보이면
iPadOS의 창 메뉴에서도 Henge를 전체화면으로 전환하세요. iPadOS가 예약한 시스템 단축키는 운영체제가 처리할 수 있습니다.
USB 마우스는 UEFI의 3바이트 boot protocol과 Windows의 4바이트 wheel report protocol을 구분합니다.
이 수정은 별도 게스트 마우스 드라이버를 요구하지 않습니다. 실제 iPad의 Bluetooth 입력과 화면 전환은 실기 검증이 필요합니다.

### 입력이 반응하지 않을 때

- **Capture input**을 누른 뒤 상태가 **Captured**인지 확인합니다. 화면을 외장 마우스로 클릭해도 입력 포커스를 요청합니다.
- **Keys / Mouse** 숫자는 앱이 전달한 입력 이벤트 횟수입니다. 숫자가 늘어도 UEFI/Windows가 해당 입력을 처리했다는 뜻은 아닙니다.
- 숫자가 늘지 않으면 호스트의 연결/입력 캡처 경로를 확인합니다. 숫자는 늘지만 메뉴가 반응하지 않으면 가상 USB의 장치 열거/게스트 드라이버를 확인해야 합니다.
- UIKit 키보드 입력은 GameController 키보드가 감지되어도 허용하며, 같은 키의 중복 이벤트는 눌림 상태로 걸러냅니다.
- USB 마우스와 설치 DVD-ROM의 PORTSC high-speed ID는 xHCI 규격의 **3**을 사용합니다. 종전 값 2는 UEFI에서 low-speed로 해석되어 실제 디스크/HID descriptor와 충돌했습니다.
- 직렬 콘솔에 메뉴가 출력되는데 Metal 화면에 이전 로고가 남는 경우, 화면 출력 문제도 별도로 확인해야 합니다. 이 변경은 Windows 설치 성공이나 UEFI 마우스 메뉴 지원을 보장하지 않습니다.

## TPM 2.0, Secure Boot, 다중 vCPU

기본값은 4 vCPU, 4 GiB 이상 RAM, TPM 2.0 활성화, Secure Boot 활성화입니다.
1~8 vCPU 중 선택할 수 있으며 설정은 다음 부팅부터 적용됩니다. Windows 11 설치 미디어에는 2개 이상 vCPU를 선택해야 합니다.
TPM은 [libtpms v0.10.3](https://github.com/stefanberger/libtpms/tree/v0.10.3)과 [OpenSSL 3.5.6](https://github.com/openssl/openssl/tree/openssl-3.5.6)을 기기용 정적 라이브러리로 빌드합니다.
TIS MMIO, ACPI MSFT0101 및 TPM2 테이블로 노출하며 가상 디스크별 TPM 상태를 유지합니다.
하드웨어 Secure Enclave 또는 하드웨어 TPM의 격리/원격 증명과는 다릅니다.
Secure Boot 모드는 [Debian AAVMF](https://packages.debian.org/trixie/qemu-efi-aarch64)의 서명 검증 가능 코드와 Microsoft 공개 키가 등록된 변수를 사용하며 별도의 변수 파일에 저장합니다.
외부 펌웨어의 실제 Secure Boot 상태는 해당 펌웨어의 정책에 따릅니다.
BitLocker 사용 후 TPM/UEFI 키 변경, TPM 상태 파일 삭제 또는 다른 시스템 디스크 연결은 복구 키를 요구할 수 있습니다.
Windows 설치 성공, Windows가 보는 TPM/Secure Boot 상태, measured boot 및 BitLocker는 아직 실제 Windows에서 검증하지 않았습니다.


## 테스트

Linux x86_64:
```sh
make test-windows-platform test-windows-boot test-windows-memory test-windows-storage test-windows-input test-windows-tis test-windows-framebuffer test-windows-gpu
gcc -std=gnu11 -Wall -Wextra -Werror -Icore -Ihost -Idevices -Iwindows -fsyntax-only \
  tests/test_windows_jit.c ios/Henge/Native/henge-windows.c
```

플랫폼 테스트는 DTB 구조·메모리/장치 주소, firmware 검사, fw_cfg 및 진단 명령
인코딩을 검사합니다. 부팅 장치 테스트는 ACPI 체크섬과 재배치, fw_cfg DMA/RAMFB
범위 검증, CFI 변수 저장 및 물리/파일 기반 guest RAM을 확인합니다.
RAM 테스트는 파일 용량 예약, close-on-exec, 256 MiB 경계의 내용 보존 및 구간별 writeback의 순환을 검사합니다.
프레임버퍼 테스트는 두 픽셀 형식, 원본/대상 패딩, 버퍼 범위 및 정수 오버플로를 검사합니다.
GPU 테스트는 실제 VirtIO/PCI 장치 코드에 테스트용 렌더러를 연결해 capset, 64비트 BAR, blob 매핑/중첩/경계,
다른 스레드의 비동기 fence, GPU/CPU scanout, GDI용 3D 리소스, 커서, reset 및 해제를 검사합니다.
이 프로토콜 테스트는 iPad GPU의 실제 셰이더 실행을 대신하지 않습니다. 실제 실행은 게스트의 `Verify-DirectX.exe`로 별도 확인해야 합니다.
스토리지 테스트는 USB DVD-ROM의 SCSI READ/INQUIRY/상태와 NVMe 큐 생성, 읽기/쓰기/flush, 경계와 phase wrap을 검사합니다.
입력 테스트는 실제 xHCI HID 제어 요청, 마우스 휠/버튼/이동 분할, boot/report protocol 전환,
대기열 포화 시 마지막 버튼 해제 보존 및 키보드 조합키와 해제를 검사합니다.
ARM64 macOS에서 `make test-windows-uefi`는 실제 번들 UEFI의 GOP 초기화와 공유 버퍼용 캡처,
캡처 사이의 화면 모드 변경 거부를 검사합니다.
CI는 같은 테스트를 디스크 기반 RAM 모드로도 실행해 Darwin의 저장 공간 예약과 작업 스레드 정지를 확인하도록 구성했습니다.
이 스모크 테스트는 Windows 설치 완료를 의미하지 않으며 CI는 실패하는 경우에도 디버깅용 IPA를 빌드합니다.

## 다음 단계

- 실제 EDK2의 GOP 초기화 후 Windows ARM64 설치와 부팅 검증, 장치 호환성 보완.
- Windows용 NVMe/USB 저장 장치 호환성과 DirectX 드라이버/Neptune/DXMT 통합의 iPad 실기 검증.
- Windows SMP, TPM, Secure Boot 및 measured boot 실기 검증; 네트워크, 오디오, 스냅샷, 4 KiB TLB 성능 최적화.
- Windows 11 라이선스 및 보안/하드웨어 요구사항을 갖춘 환경 검증.

## 소스 구조

- `windows/virt_platform.c`: 범용 ARM 보드와 FDT, 진단 payload.
- `windows/fw_cfg.c`, `windows/acpi.c`, `windows/pflash.c`: 펌웨어 부팅 장치.
- `windows/ram_backing.c`: 물리/파일 매핑 guest RAM.
- `windows/framebuffer.c`: 프레임 검증 및 재사용 Metal 버퍼로의 복사.
- `devices/virtio_gpu.c`: 가상 GPU, blob aperture, capset, fence, scanout 및 커서.
- `windows/gpu_backend.c`: Neptune/VirGL 렌더러와 DXMT/ANGLE 초기화 및 연결.
- `ios/Henge/Native/henge-windows-metal.m`: 공유 GPU 리소스의 Metal 텍스처 수명 관리.
- `ios/scripts/fetch_windows_directx.py`: 검증된 런타임 추출과 서명된 ARM64X 드라이버 CD 생성.
- `tools/windows_directx_smoke.c`: Windows에서 실제 DirectX 셰이더와 readback을 확인하는 도구.
- `ios/Henge/Native/henge-windows.c`: JIT 실행, 장치 연결 및 framebuffer.
- `ios/Henge/WindowsMetalDisplay.swift`: Metal 렌더러 및 HID 입력.
- `ios/Henge/WindowsLabView.swift`: 셋업 UI.
- `tests/test_windows_platform.c`, `tests/test_windows_boot.c`, `tests/test_windows_jit.c`: 테스트.

원본 core, devices, host 및 macOS 측 기능은 소스에 유지됩니다.
수정 코드는 원본과 동일한 GPL-2.0-or-later로 배포합니다.

번들에는 libtpms, OpenSSL 및 Debian EDK2의 라이선스 고지가 포함됩니다. OpenSSL 3의 Apache-2.0 라이선스와 결합한 앱 배포는 GPL-3.0 호환 조건을 따릅니다.

