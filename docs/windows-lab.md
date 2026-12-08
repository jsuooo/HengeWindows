# Henge Windows Lab — ARM64 bring-up
**개발 초기 버전 / Windows 설치 및 데스크톱 실행 미구현**

원본: [Leviidev/Henge](https://github.com/Leviidev/Henge) (GPL-2.0-or-later).
기준 커밋: `7b557301195f130f900b1b4cd105c9ecf0fbc109`.
Windows, Apple의 ROM, Microsoft/Apple의 OS 설치 파일은 포함하지 않습니다.

## 목표

iPad Pro M4에서 원격 PC나 클라우드 없이 Windows 11 ARM64를 구동할 수 있도록
Henge 자체 AArch64→AArch64 JIT와 MMU를 재사용하는 에뮬레이터를 개발하는 것입니다.
이 브랜치는 기존 가상 Mac 보드를 변경하지 않고 별도의 범용 보드를 추가했습니다.
x86-64 Windows 자체를 부팅하는 방식은 아닙니다.

## 구현 상태

| 기능 | 상태 |
|---|---|
| 독립적인 iOS UI 및 앱의 번들 ID | 소스 구현, Xcode 빌드 미검증 |
| ARM64 reset firmware 로더 | 구현 |
| 내장 UART/PSCI 진단 payload | 구현, 인코딩 검증; Apple ARM64에서 JIT 실행 미검증 |
| GICv3, PL011, PL031, generic timer, PCIe ECAM | Henge 장치 재사용 및 배선 구현 |
| FDT, legacy fw_cfg 기본 항목 | 구현, 호스트 단위 테스트 통과 |
| 128~4096 MiB 가상 RAM 설정, 256 MiB JIT cache 최대 사용 | 구현; 실기 메모리 한도 검증 필요 |
| 읽기 전용 raw 미디어, 32/64/128 GiB sparse raw 시스템 디스크 | 구현, 실제 게스트 DMA 미검증 |
| 직렬 출력/입력, 실행/중지, 백그라운드 시 중지 | 구현 |
| UEFI firmware 실행 및 변수 저장 | 미완성, CFI pflash 및 펌웨어별 테스트 필요 |
| ACPI / UEFI GOP / TPM / Secure Boot | 미구현 |
| Windows ARM64 설치, 부팅, 화면, 마우스, 키보드, Wi-Fi | 미구현 |
| Windows x64, Metal/DirectX GPU acceleration | 미구현 |

4 KiB 게스트 페이지는 기존 Henge의 MMU 느린 경로에 해당하며, Windows에서
올바른 동작과 성능을 검증해야 합니다. 현재 단일 vCPU입니다.

## 빌드

Mac에서 원본 Henge와 동일하게 Xcode 27 이상, xcodegen, 빌드된 Husk 체크아웃이 필요합니다.
원본의 빌드 도구와 라이선스는 유지했습니다. Windows Lab 앱의 번들 ID는
`com.jsuooo.hengewindows`, URL scheme은 `hengewindowslab`으로 분리했습니다.
SideStore가 최종 서명 과정에서 실제 bundle identifier를 바꿀 수 있습니다.

```sh
export HUSK="$HOME/Documents/Coding/Husk"
ios/scripts/fetch_deps.sh
tools/build_ios_restore.sh
make test-windows-platform test-windows-jit
make ios-lib
HENGE_ENTITLEMENTS=Henge/Henge.personal.entitlements ios/scripts/package_ipa.sh
```

`~/Desktop/HengeWindowsLab.ipa`가 생성됩니다. Mac이 없다면 실제 GitHub 포크로
이 변경을 올린 뒤 Actions > Build Henge Windows Lab IPA > Run workflow를 이용할 수
있습니다. 원본의 runner 설정을 유지했으며, 이 환경에서는 해당 워크플로우를 실행하지 않았습니다.

## 실기기 진단 순서

1. SideStore로 빌드된 IPA를 설치합니다.
2. Henge Windows Lab에서 Enable JIT를 선택하고 StikDebug 또는 지원되는 Henge JIT 도우미로 활성화합니다.
3. RAM 512 MiB, 외부 펌웨어 및 디스크 없음 상태에서 Run diagnostic을 누릅니다.
4. 목표 직렬 출력: `Henge ARM64 board: UART OK; PSCI shutdown`.
5. 성공하면 `CPU exit=7 halt=1` (HV_EXIT_HALT / HV_HALT_SHUTDOWN)로 정지합니다.
6. ARM64 raw reset firmware가 있다면 .fd/.bin/.rom 파일을 선택할 수 있습니다. Windows ISO/VHDX/PE는
   firmware 파일이 아닙니다. 이 단계가 일반 EDK2 또는 Windows 부팅을 보장하지 않습니다.

Windows 설치 미디어가 필요하더라도 현재 ISO 직접 부팅은 지원되지 않습니다.
외부 raw 디스크는 읽기 전용으로 열립니다. 앱에서 생성하는 시스템 디스크는
쓰기 가능한 sparse 파일이며 생성 시 전체 논리 용량을 미리 실제 할당하지 않습니다.
게스트가 쓰는 만큼 공간을 사용하므로 충분한 여유 공간이 필요합니다.
기존 시스템 디스크를 다시 선택하면 덮어쓰지 않습니다.

## 테스트

Linux x86_64:
```sh
make test-windows-platform
gcc -std=gnu11 -Wall -Wextra -Werror -Icore -Ihost -Idevices -Iwindows -fsyntax-only \
  tests/test_windows_jit.c ios/Henge/Native/henge-windows.c
```
플랫폼 테스트는 DTB 구조·메모리/장치 주소, firmware 검사, legacy fw_cfg 선택/읽기,
내장 AArch64 진단 명령 인코딩을 검증합니다. ASan/UBSan도 실행했습니다
(이 컨테이너는 LeakSanitizer를 지원하지 않아 누수 검사는 비활성화).
실제 ARM64 JIT 실행 테스트는 Apple ARM64에서 `make test-windows-jit`를 실행해야 합니다.
GitHub 워크플로우에 두 테스트를 추가했습니다.

## 다음 구현 단계

- 범용 ARM 보드용 검증된 EDK2 reset 경로, CFI flash/NVRAM, fw_cfg DMA 및 PEI/DXE 부팅.
- ACPI RSDP/XSDT/FADT/MADT/GTDT/MCFG 및 DSDT, 해당 테이블 전달 경로.
- UEFI GOP framebuffer 또는 Windows 호환 디스플레이 장치, iPad 렌더링 및 HID 입력.
- Windows ARM64에서 호환되는 저장 장치(ARM64 virtio 드라이버 또는 NVMe)와 부트 미디어.
- OS 부팅 후 SMP, 네트워크, 오디오, 스냅샷, 4 KiB TLB 성능 최적화.
- Windows 11의 정상 라이선스 및 보안/하드웨어 요구사항을 갖춘 설치 환경 검증.

## 구조

- `windows/virt_platform.c`: 범용 보드 주소, DTB, firmware 검사, 진단 payload.
- `windows/fw_cfg.c`: DMA 미지원 legacy firmware configuration device.
- `ios/Henge/Native/henge-windows.c`: 보드 생성, Henge JIT 실행, 장치와 디스크 연결, 콘솔.
- `ios/Henge/WindowsLabView.swift`: iPadOS에서 실행, 파일 선택, RAM, 디스크, 콘솔.
- `tests/test_windows_platform.c`: 플랫폼 단위 테스트.
- `tests/test_windows_jit.c`: Apple ARM64에서 실제 UART 및 PSCI를 검사하는 테스트.
- 원본 `core/`, `devices/`, `host/`와 macOS 측 기능은 소스에 유지되지만 앱 진입점은
  Windows Lab 전용 UI를 사용합니다(동일 JIT 메모리의 중복 실행을 방지).

수정 코드는 원본과 동일한 GPL-2.0-or-later로 배포합니다.
