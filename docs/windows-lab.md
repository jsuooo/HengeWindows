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
| Metal 화면 출력 | MetalKit 텍스처 렌더링, 실기 테스트 필요 |
| USB 키보드 및 마우스 | 범용 xHCI HID 모델, 게스트 테스트 필요 |
| Windows ARM64 설치/부팅 | 펌웨어 기반 구현 진행, 실제 OS 부팅 미검증 |
| TPM 2.0 | libtpms 기반 소프트웨어 TPM, TIS FIFO 및 디스크별 NV 상태 보존; Windows 검증 필요 |
| Secure Boot | Debian AAVMF Secure Boot 펌웨어와 Microsoft-enrolled 변수; Windows 서명 검증 실기 테스트 필요 |
| 다중 vCPU | 1~8개, PSCI CPU_ON/OFF, FDT/MADT/GIC 토폴로지 |
| DirectX/WDDM GPU 가속, 네트워크 | 미구현 |

Metal은 게스트의 선형 GOP/RAMFB 프레임버퍼를 iPad GPU로 표시합니다.
Windows 내부 Direct3D 명령을 Metal로 번역하는 가상 GPU는 아닙니다.
게스트가 프레임버퍼에 출력해야 화면이 나타납니다.

## 가상 RAM과 디스크 기반 메모리

- **Auto**: 시작 시 호스트의 가용 메모리를 확인합니다. 여유가 부족하면
  게스트 RAM 전체를 임시 sparse 파일에 256 MiB 단위로 연속 매핑합니다. OS의 파일 페이지 캐시가
  자주 접근하는 페이지를 메모리에 보관하고, 필요에 따라 디스크로 내보낼 수 있습니다.
- **Physical only**: 익명 메모리를 사용하며 시작 시 여유가 부족하면 오류를 표시합니다.
- **Disk-backed**: 항상 파일 매핑을 사용합니다. VM 정지 시 매핑과 임시 파일을 해제합니다.
- 실제 SSD에 쓰일 수 있으므로 가상 RAM 용량 + 1 GiB 이상의 여유 저장 공간이 필요합니다.
  별도의 Windows 시스템 디스크 공간도 고려하세요.
- 12GB iPad Pro M4에서는 우선 4~6 GiB Auto로 테스트하는 것이 좋습니다.
  8~16 GiB는 저장 공간과 iPadOS의 메모리 제한에 따라 더 느리거나 종료될 수 있습니다.
- 이 기능은 iPadOS의 앱 메모리 제한을 우회하지 않으며, 실행 중 RAM 크기를 바꾸거나
  익명 메모리를 자동으로 파일로 전환하는 방식은 아닙니다. 게스트 Windows의 페이지 파일과도 별개입니다.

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
make test-windows-platform test-windows-boot test-windows-storage test-windows-tis test-windows-jit test-windows-tpm
make ios-lib
HENGE_ENTITLEMENTS=Henge/Henge.personal.entitlements ios/scripts/package_ipa.sh
```

`~/Desktop/HengeWindowsLab.ipa`가 생성됩니다. Mac이 없다면
[GitHub Actions](https://github.com/jsuooo/HengeWindows/actions)의
Build Henge Windows Lab IPA > Run workflow를 이용하세요.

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
make test-windows-platform test-windows-boot test-windows-storage test-windows-tis
gcc -std=gnu11 -Wall -Wextra -Werror -Icore -Ihost -Idevices -Iwindows -fsyntax-only \
  tests/test_windows_jit.c ios/Henge/Native/henge-windows.c
```

플랫폼 테스트는 DTB 구조·메모리/장치 주소, firmware 검사, fw_cfg 및 진단 명령
인코딩을 검사합니다. 부팅 장치 테스트는 ACPI 체크섬과 재배치, fw_cfg DMA/RAMFB
범위 검증, CFI 변수 저장 및 물리/파일 기반 guest RAM을 확인합니다.
스토리지 테스트는 USB DVD-ROM의 SCSI READ/INQUIRY/상태와 NVMe 큐 생성, 읽기/쓰기/flush, 경계와 phase wrap을 검사합니다.
ARM64 macOS에서 `make test-windows-uefi`는 실제 번들 UEFI가 GOP 프레임버퍼를 설정하는지 검사합니다.
이 스모크 테스트는 Windows 설치 완료를 의미하지 않으며 CI는 실패하는 경우에도 디버깅용 IPA를 빌드합니다.

## 다음 단계

- 실제 EDK2의 GOP 초기화 후 Windows ARM64 설치와 부팅 검증, 장치 호환성 보완.
- Windows용 NVMe/USB 저장 장치 호환성 보완, 가상 GPU와 WDDM 드라이버 구현.
- Windows SMP, TPM, Secure Boot 및 measured boot 실기 검증; 네트워크, 오디오, 스냅샷, 4 KiB TLB 성능 최적화.
- Windows 11 라이선스 및 보안/하드웨어 요구사항을 갖춘 환경 검증.

## 소스 구조

- `windows/virt_platform.c`: 범용 ARM 보드와 FDT, 진단 payload.
- `windows/fw_cfg.c`, `windows/acpi.c`, `windows/pflash.c`: 펌웨어 부팅 장치.
- `windows/ram_backing.c`: 물리/파일 매핑 guest RAM.
- `ios/Henge/Native/henge-windows.c`: JIT 실행, 장치 연결 및 framebuffer.
- `ios/Henge/WindowsMetalDisplay.swift`: Metal 렌더러 및 HID 입력.
- `ios/Henge/WindowsLabView.swift`: 셋업 UI.
- `tests/test_windows_platform.c`, `tests/test_windows_boot.c`, `tests/test_windows_jit.c`: 테스트.

원본 core, devices, host 및 macOS 측 기능은 소스에 유지됩니다.
수정 코드는 원본과 동일한 GPL-2.0-or-later로 배포합니다.

번들에는 libtpms, OpenSSL 및 Debian EDK2의 라이선스 고지가 포함됩니다. OpenSSL 3의 Apache-2.0 라이선스와 결합한 앱 배포는 GPL-3.0 호환 조건을 따릅니다.
