# wsio-console

(English: [README.md](README.md).)

NRC7394 를 **WSIO 트리의 root** 로 AT 명령(HSPI)으로 제어하면서, 라즈베리파이 터미널에서
트리 노드들과 메시지를 주고받고 **송수신한 모든 것을 로그로 보여 주는** 샘플입니다.

대시보드(웹·데스크톱 앱)가 있는 고객 시스템의 모형입니다. 화면에서 "조명 켜기" 같은 조작이
일어나면 그 명령이 AT 명령으로 root 에 전달되어 노드로 나가고, 노드가 보내는 응답과 상태 보고는
호스트로 올라와 화면(여기서는 로그)에 반영됩니다.

```
 대시보드 / 이 콘솔            라즈베리파이                     NRC7394 root            트리 노드
 "light 2 on"  ──▶  wsio_host_send() ─▶ AT+WSIOSEND ──(SPI)──▶  WSIO 프레임  ──(HaLow)──▶  조명 on, ACK
 로그 / 화면   ◀──  rx 콜백         ◀─ +WSIORXD    ◀─────────  WSIO 프레임  ◀──────────  ACK, 상태 보고
```

이 샘플은 브로커 없이 호스트 애플리케이션이 직접 AT 명령으로 노드를 다루는 방식입니다.

## 구성

| 쪽 | 무엇 |
|---|---|
| 타겟 (root) | NRC7394 standalone `ATCMD_HSPI`, **`ATCMD_WSIO=y`** 로 빌드 — 명령 정의는 [`docs/atcmd_wsio.md`](../../../../../docs/atcmd_wsio.md) |
| 트리 노드 | `sample_wsio_tree` (relay / leaf). 노드의 출력(EVK 의 GPIO 10)을 조명으로 봅니다 |
| 호스트 | 라즈베리파이 (SPI 로 타겟 연결) + 이 콘솔 |

```
sdk/apps/atcmd/host/
├── raspi-atcmd-cli/        AT 명령 / HSPI 계층 (함께 빌드됨 — 두 디렉터리를 나란히)
└── wsio-console/
    ├── src/wsio_host.c/.h  호스트 API: 링크 열기, root 기동, 송신, 노드 표, 통계, 콜백
    ├── src/smartconn.c/.h  sample_wsio_tree 노드의 메시지 (조명 제어, 상태 보고 해석)
    ├── src/main.c          터미널 명령과 로그
    ├── tests/              노드 메시지 시험 (장비 불필요)
    └── tools/deploy.sh     PC 트리를 Pi 로 복사 + Pi 에서 빌드
```

**대시보드 앱에 옮길 때**는 `wsio_host.c/.h` 를 그대로 가져가고(앱의 백엔드가 이 API 를 부름),
`smartconn.c/.h` 는 실제 노드 애플리케이션의 메시지 형식으로 바꾸면 됩니다. `main.c` 는 그 둘을
쓰는 예입니다.

## 1. 준비

### 1.1 타겟 (root) FW

NRC7394 standalone `ATCMD_HSPI` 를 **`ATCMD_WSIO=y`** 로 빌드합니다.

```bash
# PC, 저장소 최상위 (arm-none-eabi 툴체인이 PATH 에 있는 셸)
make select target=nrc7394.standalone APP_NAME=ATCMD_HSPI ATCMD_WSIO=y
make clean; make
# → out/nrc7394/standalone_xip/ATCMD_HSPI/nrc7394_standalone_xip_ATCMD_HSPI_4M.bin
```

이 이미지를 타겟 flash 에 굽고 XIP 로 부팅합니다. root 의 동작과 AT 명령은
[`docs/atcmd_wsio.md`](../../../../../docs/atcmd_wsio.md) 에 있습니다.

### 1.2 트리 노드

노드들에는 `sample_wsio_tree` 를 굽습니다.

```bash
make select target=nrc7394.standalone APP_NAME=sample_wsio_tree
make clean; make
# → out/nrc7394/standalone_xip/sample_wsio_tree/nrc7394_standalone_xip_sample_wsio_tree_4M.bin
```

root SoftAP 의 SSID·보안·채널과 트리 beacon interval 은 노드들과 같아야 합니다. 이 콘솔의 SoftAP 기본값은
`sample_wsio_tree` 의 값(`wsio_tree`, WPA3-SAE, `wsio_tree_12345678`, 918.0 MHz@4 MHz, US)이고,
beacon interval 은 root FW 의 4000 TU(고정) 가 노드와 같습니다. 노드 설정을 바꿨다면
콘솔 옵션(`-s`, `-k`, `-p`, `-F`, `-C`)도 같게 맞춥니다.

### 1.3 라즈베리파이

콘솔은 라즈베리파이의 spidev(사용자 모드 SPI 장치 드라이버)로 타겟과 AT 명령을 주고받습니다.
AT Command 사용자 가이드(`doc/package_docs/nrc7394/release_docs/standalone/UG-7394-006-AT_Command.pdf`)의
**"2.1.2 HSPI"** 대로 SPI 를 켭니다.

1. `sudo raspi-config` 에서 SPI 인터페이스(Interface Options → SPI)를 켭니다(Yes).
2. `/dev` 에 `spidev0.0` 과 `spidev0.1` 이 생기지 않으면 `/boot/config.txt` 를 열어 확인합니다.
   - `dtparam=spi=on` 이 주석 없이 있어야 합니다.
   - `dtoverlay=newracom` 은 주석 처리합니다. 이 overlay 는 host 모드 드라이버(nrc.ko)용으로 SPI 를 쓰므로
     ATCMD(HSPI) 와 같이 쓸 수 없습니다.

   ```
   dtparam=spi=on
   ...
   #dtoverlay=newracom
   ```
3. 라즈베리파이를 재부팅한 뒤 `ls /dev/spidev0.*` 로 `spidev0.0`, `spidev0.1` 이 보이는지 확인합니다.

MQTT 브로커 같은 다른 구성 요소는 필요 없습니다. SPI 는 한 프로그램만 쓸 수 있으므로, 같은 타겟을
다른 호스트 프로그램(`raspi-atcmd-cli` 등)과 동시에 쓰지 마세요.

## 2. 빌드

```bash
# Pi 에서 (raspi-atcmd-cli 와 wsio-console 이 나란히 있는 상태)
cd wsio-console
make
make test                       # 노드 메시지 만들기·해석 시험 (장비 불필요)
```

```bash
# PC 에서: 두 디렉터리를 Pi 의 /home/pi/atcmd-host 로 복사하고 Pi 에서 빌드
sdk/apps/atcmd/host/wsio-console/tools/deploy.sh pi@<Pi 주소> [원격 디렉터리]
```

gcc 만 있으면 되고 외부 라이브러리는 필요 없습니다.

## 3. 실행

```bash
sudo ./wsio-console                     # SoftAP 를 root 로 올리고(이미 돌면 그대로) 명령을 받음
sudo ./wsio-console -n                  # SoftAP 는 건드리지 않고 지금 상태로
sudo ./wsio-console -o /tmp/wsio.log    # 로그를 파일에도 남김
sudo ./wsio-console -n < /dev/null      # 명령 없이 수신만 계속 기록 (Ctrl-C 로 종료)
sudo ./wsio-console -n < script.txt     # 파일의 명령을 차례로 (wait <초> 로 간격)
```

| 옵션 | 설명 |
|---|---|
| `-D <device>` | SPI 장치 (기본 `/dev/spidev0.0`). `-U` 와 함께면 UART 장치 |
| `-c <hz>` | SPI 클럭 (기본 20000000) |
| `-E <0..3>` | SPI EIRQ: 0 low, 1 high, 2 falling, 3 rising (기본: 폴링) |
| `-U`, `-b <baud>`, `-f` | SPI 대신 UART (`-D /dev/ttyAMA0`, 기본 115200), `-f` 는 RTS/CTS |
| `-n` | SoftAP 를 올리지 않고 타겟을 그대로 사용 |
| `-C <cc>` `-F <freq[@bw]>` `-s <ssid>` `-k <security>` `-p <password>` | root SoftAP. 기본은 `sample_wsio_tree` 의 값: `US`, `918.0@4`, `wsio_tree`, `wpa3-sae`, `wsio_tree_12345678` |
| `-m <n>` | 최대 결합 수 (기본: FW 의 `MAX_STA`) |
| `-r <0\|1>` | fast connect 끄기·켜기 (기본 1); 콘솔이 SoftAP 를 올리기 전에 `AT+WFASTCONN` 으로 보냄, `-n` 이면 안 보냄 (펌웨어 기본은 꺼짐; Canopy 아래에서는 Canopy 의 Start 가 맞춤) |
| `-o <file>` | 로그를 파일에도 추가 |
| `-x` | 모든 프레임의 바이트도 로그에 |
| `-v` | AT 송수신 줄을 모두 출력 (디버그) |

`sudo` 는 `/dev/spidev0.0` 과 EIRQ GPIO 접근 때문입니다.

## 4. 명령

`<node>` 는 `all`(모든 노드), MAC(`88:57:1d:f1:e0:f1` 또는 `88571df1e0f1`), 또는 `list` 에 나온 번호입니다.

| 명령 | 동작 |
|---|---|
| `light <node> on\|off` | 노드의 조명 켜기·끄기 (CTRL SET) — 노드가 ACK 로 상태를 돌려줌 |
| `get <node>` | 조명 상태 묻기 (CTRL GET) — ACK 로 응답 |
| `report <node>` | 전체 상태 보고(LINKSTAT)를 지금 요청. `all` 이면 노드들이 3초 안에 흩어서 응답 |
| `send <node> <text>` | 텍스트를 그대로 보냄 |
| `sendhex <node> <hex>` | 바이트를 보냄 (`05 02 00 01 00`, `0502000100` 모두 가능) |
| `list` | 이 콘솔이 들은 노드와 마지막 상태 (hop, RSSI, 조명, 수신 수, 마지막 수신) |
| `tree` | root 의 노드 표 (`AT+WSIOTREE?`) — 릴레이 뒤 노드까지 |
| `query` | 모든 노드에게 root 노드 표용 보고를 요청 (`AT+WSIOTREE`) |
| `ping <node> [count]` | 트리 echo (기본 5회) |
| `status` / `stats` | root 상태 (`AT+WSIO?`) / FW 카운터·heap (`AT+WSIOSTAT?`) |
| `txres on\|off` | 프레임별 송신 결과(다음 홉 ACK) 이벤트 |
| `hex on\|off` | 모든 프레임의 바이트도 로그에 |
| `at <AT 명령>` | AT 명령을 그대로 (응답 줄은 `[AT]` 로그) |
| `wait <초>` | 대기 (스크립트용) |
| `help`, `quit` | |

## 5. 로그

한 줄에 하나, 시각과 종류가 붙습니다. `-o` 를 주면 같은 줄이 파일에도 남습니다.

| 종류 | 무엇 |
|---|---|
| `SYS` / `ERR` | 콘솔 자신의 상태와 오류 |
| `CMD` | 입력한 명령 |
| `TX` | 노드로 보낸 프레임 (노드 메시지면 뜻을 풀어서) |
| `RX` | 노드에서 온 프레임 (보낸 노드의 MAC — 릴레이를 몇 단 거쳐도 그 노드) |
| `JOIN` / `LEFT` | root 에 직접 결합·이탈한 노드 |
| `EVT` | FW 이벤트: root 기동, 송신 완료·실패, 송신 결과, ping, 수신 큐 넘침 |
| `STAT` / `TREE` / `LIST` / `AT` / `HELP` | 명령의 응답 |

## 6. 노드 메시지 (`sample_wsio_tree`)

모든 프레임은 1바이트 타입 + 본문입니다(`sdk/apps/sample_wsio_tree/wsio/multi_role_wsio_app.h`).

| 타입 | 방향 | 본문 |
|---|---|---|
| `0x03` LINKSTAT | 노드 → root | `smartconn.LinkStatus` protobuf (MAC, parent, hop, RSSI, 버전, 후보) + 필드 15 = 조명 상태. 60초마다, 붙은 직후, 요청받았을 때 |
| `0x05` CTRL | root → 노드 | `01 <seq 2B> <0/1>` SET, `02 <seq 2B> <flags>` GET (flags 1 = 보고도, 2 = ACK 없이) |
| `0x05` CTRL | 노드 → root | `81 <seq 2B> <상태>` ACK |
| `0x06` EVENT | 노드 → root | `01 <부팅 횟수 4B> <리셋 원인>` REBOOT |

다른 노드 애플리케이션이면 `smartconn.c` 를 그 형식으로 바꾸면 됩니다. `send` / `sendhex` 는 형식과
상관없이 바이트를 그대로 보냅니다.

## 7. 호스트 API (`wsio_host.h`)

```c
wsio_host_hif_t hif = { WSIO_HOST_HIF_SPI, "/dev/spidev0.0", 20000000, -1, false, false };
wsio_host_softap_t ap = { "US", "918.0@4", "wsio_tree", "wpa3-sae", "wsio_tree_12345678", 0, 1 };
wsio_host_cb_t cb = { on_rx, on_station, on_event, app_ctx };

wsio_host_open(&hif, &cb);          /* 링크와 수신 스레드 */
wsio_host_wait_ready(15000);        /* AT 응답 대기 */
wsio_host_root_start(&ap, NULL);    /* root SoftAP (이미 돌면 그대로) */

wsio_host_send(mac, data, len);     /* 노드 하나로, mac == NULL 이면 전체로 */
wsio_host_nodes(table, max);        /* root 의 노드 표 */
```

- 콜백(`rx`, `station`, `event`)은 수신 스레드에서 불립니다. 막히지 않게 하고, 그 안에서 AT 를 보내는
  `wsio_host_*` 함수를 부르지 마세요 — 큐에 넣어 다른 스레드에서 처리합니다.
- 보내는 함수들은 내부 잠금으로 직렬화되므로 `AT+WSIOSEND` 와 그 데이터 사이에 다른 명령이 끼지 않습니다.
- `wsio_host_send()` 의 0 은 "타겟이 받았다" 까지입니다. 실제 송신 결과는 `SEND_DONE` / `SEND_ERROR`
  이벤트로, 다음 홉 ACK 까지 알고 싶으면 `wsio_host_tx_result(true)` 뒤의 `TX_RESULT` 이벤트로 옵니다.
- 노드까지 갔는지의 최종 확인은 노드의 응답(위의 CTRL ACK 같은)으로 합니다.

## 8. 알려진 제약

- 콘솔은 FW 의 수신 큐(16 프레임 / 8 KB)를 계속 비워야 합니다. 호스트가 읽지 않는 동안 온 프레임은
  쌓이다 넘치면 버려지고(`stats` 의 `dropped`), 다음에 연결하면 쌓여 있던 것이 한꺼번에 나옵니다.
- `list` 는 이 콘솔이 실행된 뒤 들은 노드만 압니다. 트리 전체는 `tree`, 지금 상태는 `report all` 로 받습니다.
- 노드가 결합한 뒤 약 1초 안에 타겟이 리셋되면, fast connect 가 그 결합 이전의 기록을 복원해 그 노드와
  키가 어긋날 수 있습니다(양쪽 모두 연결된 줄 알아 스스로 복구되지 않음 — 그 노드가 `get`·`ping` 에 답하지 않음).
  `at AT+WFASTCONN=2` 로 기록을 지우고 `at AT+WSOFTAP=0` 뒤 콘솔을 다시 실행해 SoftAP 를 새로 올리면 풀립니다.
