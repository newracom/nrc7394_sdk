# Canopy WebUI (nrc-canopy)

WSIO 트리 root 가 붙은 라즈베리파이에서 도는 **웹 UI + JSON API** 입니다. 트리 지도, 노드 표, 명령 전송,
트리 설정, FOTA, 이력/재생, 설정 플래너, 로그인/권한, 감사 로그, 백업/복원, 여러 root(사이트)를 한 화면에서
다룹니다. Python 3.7+ 표준 라이브러리 + pyserial 만 씁니다(buster 그대로).

Canopy(이 WebUI 와 SDK 의 Canopy 모듈 `api_canopy.h`)는 **참조 구현**입니다. 트리의 노드를 트리를 통해 감시·제어하고
펌웨어를 갱신할 수 있음을 보여 주고, 평가와 시험에 쓰는 예제입니다. 완성된 제품 기능이 아닙니다 - 노드 제어와
Node FOTA 는 암호학적으로 인증하지 않으며, 프레임 형식은 SDK 릴리즈 사이에 바뀔 수 있습니다. 사용 여부는 제품을
만드는 쪽이 정하고, 제품에는 WSIO·트리 API 위에 자체 관리 기능을 구현하는 것을 전제로 합니다.

기능·API 의 자세한 설명은 영문 [`README.md`](README.md), [`docs/api.md`](docs/api.md),
[`docs/adapters.md`](docs/adapters.md) 를 보세요.

## 1. 설치 (3줄)

SDK 의 `sdk/apps/atcmd/host/` 디렉터리를 통째로 Pi 에 복사한 뒤:

```sh
cd host/nrc-canopy
sudo ./nrc-canopy-install.sh --iface at_spi --enable     # root 연결 방식은 §2
# 브라우저: http://<pi 주소>:8090/
```

설치되는 것:

| 무엇 | 어디 |
|---|---|
| 프로그램 (canopy + static) | `/usr/local/lib/nrc-canopy` |
| 실행 파일 | `/usr/local/bin/nrc-canopy` (`nrc-canopy --help`) |
| 설정 | `/etc/nrc-canopy.conf` (`0640 root:pi` — `[root] password` 가 들어 있음) |
| 데이터 (녹화, 이력, 사용자, 감사 로그…) | `/var/lib/nrc-canopy` |
| 서비스 | `nrc-canopy.service` (`User=pi`, `journalctl -u nrc-canopy -f`) |

옵션:

| 옵션 | 뜻 |
|---|---|
| `--iface cli\|at_uart\|at_spi` | root 연결 방식(§2). 안 주면 `adapter = none` — UI 의 Interface 화면에서 고릅니다 |
| `--dev PATH` | `--iface` 의 장치를 기본값 대신 |
| `--port N` | HTTP 포트(기본 8090) |
| `--sim` | 하드웨어 없이 가상 트리(§4) |
| `--enable` | 서비스 enable + 시작. 없으면 설치만 (`sudo systemctl enable --now nrc-canopy`) |
| `--no-apt` | apt 안 씀: pyserial 을 `pip3 --user` 로 |
| `--force-conf` | `/etc/nrc-canopy.conf` 를 기본 파일로 덮어씀(기본은 유지) |
| `--uninstall` | 제거(§6) |

- 다시 실행해도 됩니다(멱등): 프로그램은 새로 깔고, 설정·데이터는 그대로 둡니다. `--iface`/`--dev`/`--port`/`--sim`
  을 주면 **유지된 설정 파일에도** 그 값만 써 넣습니다.
- 서비스 사용자는 `pi`(다른 사용자: `sudo SVC_USER=<user> ./nrc-canopy-install.sh …`). `dialout`/`spi`/`gpio`
  그룹이 있으면 넣습니다.
- `DESTDIR=/tmp/x ./nrc-canopy-install.sh --sim` 은 root 권한 없이 `/tmp/x` 아래에만 파일을 까는 시험 설치입니다
  (apt·pip·사용자·systemctl 안 건드림).

### deb 로 설치 (다른 방법)

```sh
sh packaging/build_deb.sh                       # -> dist/nrc-canopy_<version>_all.deb (dpkg-deb 필요)
sudo apt install ./dist/nrc-canopy_<version>_all.deb
# /etc/nrc-canopy.conf 를 고친 뒤의 재설치(비대화형): conffile 질문을 건너뛰려면
sudo apt install -y -o Dpkg::Options::=--force-confold ./dist/nrc-canopy_<version>_all.deb
```

deb 는 `/usr/lib/nrc-canopy`, `/usr/bin/nrc-canopy`, 시스템 사용자 `nrc-canopy` 로 설치됩니다. 서비스 이름이 같으므로
**스크립트 설치와 deb 중 하나만** 쓰세요(deb 가 깔려 있으면 스크립트는 멈추고 `apt remove` 를 안내합니다). deb 에서 스크립트로(또는 그 반대로) 옮기면 `/var/lib/nrc-canopy` 의 소유자가 바뀌어야 하며, 스크립트는 설치 때 그 트리를 서비스 사용자로 `chown -R` 합니다(deb 로 돌아갈 때는 `sudo chown -R nrc-canopy:nrc-canopy /var/lib/nrc-canopy`).

## 2. 인터페이스 3종

| `--iface` | root | 연결 | 기본 장치 |
|---|---|---|---|
| `cli` | `sample_wsio_tree` root(샘플 이미지, NVS `system_role softap`)의 콘솔 UART(`wsioh` 호스트 인터페이스) | USB-UART | `/dev/ttyUSB0` |
| `at_uart` | ATCMD WSIO root (`AT+WSIO*`) | UART | `/dev/ttyAMA0` |
| `at_spi` | ATCMD WSIO root | Pi 의 HSPI, `wsio-console` 경유 | `/dev/spidev0.0` |

- `cli` 는 샘플 root 의 콘솔(115200)에 붙어 Canopy 가 AT root 와 같은 방식으로 프레임을 직접 만들어 보냅니다(연결 때
  `wsioh on` 으로 호스트 인터페이스를 켬, 노드 정보·제어·ping·설정은 콘솔의 `wsio info / ping / cfg`, `canopy nctrl`). 샘플
  root 에는 root 시작/정지/재시작, Root FOTA, Root AP 설정, fast connect 설정, 부모 지정이 없어 이유와 함께 "사용 불가"로
  보입니다(docs/adapters.md "cli").
- `at_spi` 는 옆 디렉터리의 `wsio-console` 프로그램을 씁니다. 없으면 설치 스크립트가 `../wsio-console` 을
  빌드해 `/usr/local/bin/wsio-console` 로 넣습니다(`raspi-atcmd-cli` 가 나란히 있어야 함).
- wsio-console 빌드가 EIRQ GPIO 때문에 root 권한이 필요하면: `sudo systemctl edit nrc-canopy` → `[Service]`
  `User=root`.
- 인터페이스는 UI(설정 → Interface 화면)에서 실행 중에 바꿀 수도 있습니다. 설정 파일은 시작 시의 연결만 정합니다.
- UI 에서 Connect 한 연결은 `<data_dir>/interface.json` 에 기억되어, 다음 시작(서비스 재시작, Pi 재부팅) 때
  같은 방식으로 다시 붙습니다 — Connect 를 다시 누를 필요가 없습니다. 명령행이나 설정 파일의
  `[interface] adapter` 가 정해져 있으면 그쪽이 우선합니다. UI 에서 Disconnect 하면 기억을 지우고, 다음 시작도
  연결 없이 뜹니다. root SoftAP 자체는 root 의 fast connect 가 켜져 있으면 root 펌웨어가 복원하므로 Start 를 다시
  누를 일이 없고, 꺼져 있으면 자동 시작(`[root] auto_start`)이 약 20 초 뒤 다시 올립니다. fast connect 는 펌웨어
  기본이 꺼짐이고, Canopy 가 관리하는 root 는 설정 → 네트워크의 Fast connect 를 끄지 않는 한 켜져 있습니다(Canopy 가
  Start / Restart 때 SoftAP 를 올리기 전에 `AT+WFASTCONN=1` 로 맞추고, root 는 그 값을 NVS 에 저장).

### SDK 노드 정보 vs 앱 기능

- **SDK**(모든 노드, 앱과 무관): WSIO tree 서비스의 노드 정보/제어. 폴링이 노드마다 `AT+WSIOTREE="<mac>"`(샘플 root 는
  콘솔의 `wsio info <mac>`)로 물어 fw, 부팅 횟수, 부팅 원인, uptime, free heap, MCS, AID 경로, FOTA 상태를 보여 주고, Send 의
  `ping`/`reboot`/`clean`/`clean_noreboot` 와 FOTA 체인의 재부팅 확인·census 도 이것을 씁니다.
  ATCMD root 에서는 노드 MCS 도(`AT+CANOPYNCTRL="<mac>",3,<mcs>`: 고정 MCS 0..7/10 또는 RC = 레이트 제어, 노드 NVS 저장):
  노드 상세에서 한 대, 설정 → 노드 MCS 에서 전체 노드를 한 대씩 간격을 두고(그룹 프레임 아님) 바꿉니다. 노드 표의 MCS 열은
  마지막 TX MCS(작은 숫자는 노드가 마지막으로 받아들인 설정)입니다.
- **앱 기능**(sample_wsio_tree 전용): `light_on`/`light_off`, raw 앱 프레임, LINKSTAT 폴링. 설정의
  `[app] controls = light`(deb 설정 기본, 키가 없는 설정도 `light`: 노드가 sample_wsio_tree 조명 기능을 씀; 다른 노드 앱이면 `none`), `[app] linkstat_poll = 1`(노드 정보 대신 LINKSTAT 폴링).
- **Send 자동 재전송**(제어 → Send 의 **자동 재전송** 0..5, 기본값은 설정 `[app] send_resend`, 비어 있으면 0): ACK 대기 뒤에도
  ACK 가 없는(또는 전송 실패한) 노드에 같은 명령을 최대 그 횟수만큼 더 보냅니다. 매 회차 뒤에 같은 ACK 대기(그 회차 노드 수
  기준)를 하고, 남은 노드가 없으면 일찍 끝나며, 어느 시도의 ACK 든 인정합니다(앱 CTRL: 시도마다 새 seq, 이전 seq 도
  계속 대기; SDK 노드 정보/제어: 노드의 응답). 결과 표의 **시도** 열이 보낸 횟수, 상태 줄이 진행 중인 회차, 취소는 다음 회차 전에
  멈춥니다. 유니캐스트만, 두 번 받아도 무해하거나 확인할 수 있는 동작만: ping/노드 정보, light, report, MCS, 그리고
  ATCMD 루트의 SDK reboot/clean 은 노드 정보가 "재부팅 안 됨"이라고 한 노드에만 다시 보냅니다. 브로드캐스트, raw 프레임,
  앱 reboot, 재부팅 없는 clean 은 다시 보내지 않습니다("1회만" 표시와 이유). **실패 재전송** 버튼은 그대로입니다.
- **트리 전체 브로드캐스트**(`AT+WSIOBC` 가 있는 ATCMD root): 제어 → Send 의 모드 **브로드캐스트**(대상 "전체"만)와
  설정 → 노드 값의 **한 번에 브로드캐스트**(보고 모드·주기, 트리 설정 쓰기). 루트가 신뢰 브로드캐스트 한 번(`AT+WSIOBC=256,"<hex>"[,<복사본 1..4>]`)으로
  모든 노드에 보내며, 노드가 응답하지 않는 프레임만 보냅니다(보고 설정 RCFG, 조명 켜기/끄기 SET, 트리 설정 CFG SET 과
  raw CTRL 의 NOACK 형식; ping, reboot, MCS, 설정 읽기처럼 노드가 응답하는 동작은 유니캐스트만). 조명 브로드캐스트는 SET 뒤에
  NOACK 플래그 바이트(`05 01 seq 상태 02`)를 붙이며, 그 바이트 이전 펌웨어의 노드는 플래그를 무시하고 각자 ACK 합니다.
  행 상태는 루트의 `BC_DONE` 으로만 정해집니다: 2 → "브로드캐스트 보냄",
  3 → "일부 보냄", 오지 않음 → "결과 모름"(at_spi 는 wsio-console 이 BC_DONE 을 전달하지 않아 항상 이것). "성공"은 없고
  자동 재전송도 없으며, 실제 반영 여부는 노드 보고로 확인합니다. 샘플 root 와 `AT+WSIOBC` 가 없는 예전 ATCMD 이미지
  (맨 ERROR 응답)에서는 이유와 함께 꺼집니다.
- **노드 트리 설정**(sample_wsio_tree 의 CTRL CFG, op 0x1b): 노드 패널의 **설정** 블록이 노드가 마지막으로 답한 값을
  읽은 시각과 함께 보여 줍니다(비콘 손실 감지, BSS max idle, 비콘 주기(부모/자기 릴레이), Smart Connection sig_min /
  sig_margin / sig_dead / 부모 선택, acked_dead_n, keep_alive_max_s, tree_lost_s, fast connect, 부모가 준 BSS max idle,
  부모 비콘 마지막 수신 뒤 경과 시간, 다음 부팅용 fast connect·relay 최대 자식 수 저장값(CFG 상태 0x87..0x8a; 뒤 두 개는
  "노드 자체 저장 설정"에서 쓰기 가능, -1은 저장값 삭제); **지금 읽기**로 바로 묻기).
  "다음 시작부터"로 표시된 값은 저장만 되었고 노드가 재부팅한 뒤 적용됩니다. 쓰기는 설정 → 노드 → 노드 값의
  **트리 설정**: 연결 유지 / 로밍 묶음과 **고급**(노드가 원격으로 받는 모든 키), 대상 한 대 / 그룹 / 전체, 미리보기(정확한
  프레임), 전체일 때 한 대씩(노드별·키별 결과) 또는 브로드캐스트(응답 없음, 뒤에 **다시 읽기**로 확인). 읽기는 전체여도
  항상 한 대씩입니다. 범위 밖 값과 원격으로 못 쓰는 키(oui, acked_uplink, disc_mode, bi_ofs_min/max_tu)는 보내기 전에
  거부합니다. beacon_loss_min_ms=0(비콘 손실 감지 끔, 다음 시작부터)과 acked_dead_n=0(업링크 끊김 판정 끔, 바로 적용)을
  둘 다 끄면 죽은 부모에 그 부모의 BSS max idle 또는 재부팅 때까지 붙어 있게 된다는 경고가 나옵니다. 값은 메모리와
  세션 기록에만 남습니다(재생 시 복원).
- **노드 앱 계약**: 노드 앱은 시작 시 `nrc_wsio_tree_set_identity(fw_id, boots)` 한 번만 부르면 됩니다(선택:
  `nrc_canopy_set_nctrl_hook()`, SDK FOTA 수신 hook). 그것만으로 Canopy 가 fw/부팅 횟수/부팅 원인/uptime/heap 을
  보이고 reboot/clean/FOTA 를 할 수 있습니다. light 등은 샘플 앱 전용입니다.
- **Canopy 모듈 없이 빌드된 root**: 노드 제어(reboot/clean/MCS, `AT+CANOPYNCTRL`, `canopy nctrl`)와 부모 지정
  (`AT+CANOPYPARENT`)은 Canopy 모듈의 것이라 그런 root 에는 없습니다. Canopy 는 따로 묻지 않고(선로에 새 명령 없음)
  root 가 어차피 보내는 노드 정보 응답의 필드 수로 압니다: 모듈이 있으면 23 개(오래된 Canopy root 는 18..22), 없으면
  트리의 13 개. 알기 전에는 예전처럼 "있음"으로 다루고, 없다고 알면 그 제어들을 이유(`root_no_canopy`)와 함께 끄며
  (Send 동작, 노드 패널의 MCS·Unpin·Reset - Reset 은 재부팅이 앱 CTRL 로 가면 그대로 -, 이동 대화상자) 노드
  정보(`ping`), 앱 CTRL, FOTA 체인은 그대로 씁니다. root 가 리셋되거나 연결이 다시 붙으면 다시 "모름"이 됩니다.
  `AT+CANOPY*` 에 코드 줄 없이 `ERROR` 만 오면(sample root 는 콘솔 자신의 `Unknown command: canopy` 응답일 때만)
  "root 가 이 명령을 모름: Canopy 없이 빌드되었거나 오래된 펌웨어"로 보여 줍니다(docs/adapters.md "A root without
  the Canopy module").

### 트리 갱신과 노드 동작 (AT 루트)

- **트리 읽기**는 루트 메모리의 노드 표(`AT+WSIOTREE?`, 공중 시간 없음)라 기본 10 s 마다 읽고(최소 5 s), 새 표가 오면
  트리 화면이 바로 바뀝니다. **노드 정보**(노드마다 `AT+WSIOTREE="<mac>"`, 공중 왕복 하나)는 따로 기본 300 s 주기에
  고르게 흩어 묻고, 링크 연결이나 루트 재시작(ROOT_UP) 뒤 300 s 동안은 묻지 않습니다(정전 복구 때 질의 폭주 방지).
  Canopy 는 트리 요청을 한 번에 하나만 보내므로(Canopy 자신의 규칙: 루트 메모리를 읽는 `AT+WSIOTREE?` 는 busy 가
  없음) 트리 읽기는 진행 중인 노드 질의를 기다렸다가 먼저 갑니다. 노드 질의(`AT+WSIOTREE="<mac>"`)나 노드 제어
  (`AT+CANOPYNCTRL`, `AT+CANOPYPARENT`)의 `ERROR`(`:2`)는 busy 가 아니라 **요청을 보내지 못함**입니다: 노드로 가는
  경로도 flood 할 릴레이도 없거나 flood 예산을 다 씀, TX 버퍼 없음, 메모리 없음. busy(`:2`)는 전체 노드 질의
  `AT+WSIOTREE`(앞서 트리 태스크에 넣은 요청이 아직 처리되지 않음)와 `AT+WSIOPING`(echo 진행 중)에만 있습니다. 제어 → 노드 폴링에서 세 값을 바꾸면 `<data_dir>/poll.json` 에 남아 설정 파일보다 우선합니다(현장 설정 파일이
  `tree_poll_s = 60` 이면 여기서 10 으로 바꾸세요).
- 지도 요약과 인터페이스 화면의 루트 카드에 **가동 시간**(Canopy, 루트 링크, 루트 — Canopy 가 본 ROOT_UP 기준, 못
  봤으면 "알 수 없음")과 마지막 트리 읽기·노드 폴링 시각이 나옵니다.
- 노드 패널의 **Ping** 은 AT 루트에서 트리 echo(`AT+WSIOPING`, 3회)로 동작하고 결과가 패널과 이벤트 센터에 남습니다.
  **Reset** 은 노드 재부팅입니다(SDK 노드 제어 `AT+CANOPYNCTRL`, `[app] controls` 에 ctrl 이 있으면 앱 CTRL). 예전 Canopy 루트의 Scan·Search·Monitor 버튼은
  없어졌습니다. 쓸 수 없는 제어(모듈 없는 루트, 그 기능이 없는 노드 펌웨어)는 꺼져 있고 마우스를 올리면 이유가 나옵니다.
- **드래그 이동**(부모 지정, `AT+CANOPYPARENT`): 노드는 듣지 못한 부모도 받아들입니다(결과 0). 다음 스캔 주기에 그
  부모를 직접 probe 하고, 응답이 없으면 나중에 요청을 버립니다(once 는 버림, pin 은 풂; 다음 응답의 `<pin>` bit 2).
  "모르는 부모"(결과 2)는 directed probe 없이 빌드된 노드만 답합니다.

### 설정 화면 = root 의 설정

설정(Settings) 화면은 **root 자신의 설정**만 다룹니다. 노드의 설정(scope `node`: Smart Connection, 업링크,
relay 의 키 19개 — `tree_lost_s`, `rp`, `sig_*`, `report_period_s`, `relay_beacon_interval_tu` 등)은 root 에서
노드로 내려보낼 방법(remote cfg)이 없으므로 **보이지도 않고 받지도 않습니다**(`POST /api/settings` 는 400
`NODE_KEY`). 노드 설정은 각 노드(빌드 / NVS)에서 바꾸세요. 플래너의 추천표에는 참고용으로 남아 "노드" 표시가 붙고,
"설정으로 보내기" 는 root 키만 넘깁니다. 예전 프로필의 노드 키는 적용 때 건너뜁니다.

**릴레이 MAC** 탭: 릴레이는 STA MAC(노드)과 SoftAP MAC(자식이 부모로 보고하는 MAC)이 다릅니다. 루트가 어느
SoftAP 가 누구 것인지 알려 주지 않으면 자식들이 "? cd:cf:74" 같은 알 수 없는 부모 밑에 그려집니다. 규칙(마지막 바이트
+N / XOR / 첫 바이트 0x02 비트 / 없음; 기본 STA = SoftAP + 1)을 정하면 그 STA MAC 이 아는 노드일 때 그 노드 밑으로 합칩니다
(트리 지도, 노드 상세, 부모 열, 플래너). 모르는 MAC 이면 그대로 두고, 루트 SoftAP 는 합치지 않습니다. 저장 전에 미리보기로
어떤 부모가 합쳐지는지 볼 수 있고, 규칙은 `<data_dir>/ap_rule.json` 에 남습니다.

**루트 AP** 탭(맨 앞, AT root 전용 — `at_uart` / `at_spi`): root SoftAP 와 무선 설정을 root 에서 AT 질의로 읽고
AT 명령으로 바꿉니다.

| 항목 | 읽기 | 쓰기 | 적용 시점 |
|---|---|---|---|
| SSID · 보안(open / wpa2 / wpa3-sae) · 주파수@대역폭 | `AT+WSOFTAP?` | 시작/재시작의 `AT+WSOFTAP=…` | 다음 SoftAP 시작 |
| 비밀번호 (쓰기 전용, 절대 다시 보여 주지 않음) | — | 〃 | 다음 SoftAP 시작 |
| 국가 | `AT+WCOUNTRY?` | 시작 전 `AT+WCOUNTRY="…"` | 다음 SoftAP 시작 |
| BSS max idle (주기, 재시도) | `AT+WBSSMAXIDLE?` | `AT+WBSSMAXIDLE=p[,r]` | 다음 SoftAP 시작 (시작마다 다시 보냄) |
| 최대 스테이션 | `AT+WMAXSTA?` | `AT+WMAXSTA=n` | 즉시 (root NVS 보관) |
| 인증 제어 (on, slot, TI min/max, scale) | `AT+WAUTHCTRL?` | `AT+WAUTHCTRL=…` / `=0` | 즉시 — SoftAP 시작이 빌드 기본으로 되돌리므로 시작마다 다시 보냄 |
| 루트 MCS (고정 0..7/10 또는 레이트 컨트롤) | `AT+WRATECTRL?`, `AT+WMCS?` | `AT+WRATECTRL=1` 또는 `=0` + `AT+WMCS=n` | 즉시 — 시작마다 다시 보냄 |
| TX 파워 (auto / fixed / limit, dBm) | `AT+WTXPOWER?` | `AT+WTXPOWER=dBm,"type"` | 즉시 (시작마다 다시 보냄) |
| fast connect (설정 → 네트워크 카드의 Fast connect) | `AT+WFASTCONN?` | 시작/재시작(SoftAP)·자동 시작 직전, 다를 때만 `AT+WFASTCONN=0` / `=1` | 다음 SoftAP 시작 |
| 자식에게 가는 그룹 프레임 (그룹 프레임 1개 / 스테이션마다 유니캐스트 복사) | `AT+WSIOBCMC?` | `AT+WSIOBCMC=0\|1` | 즉시 — root 시작·fast connect 복원이 0으로 되돌리므로 시작마다 다시 보냄 (FOTA는 브로드캐스트 구간 뒤 되돌림) |
| Probe 응답 정책 (legacy / always / prob k,n) | `AT+WPRESP?` (SoftAP 실행 중만) | `AT+WPRESP=mode[,k,n]` | 즉시 — 시작마다 다시 보냄 |
| 그룹 키(GTK) 갱신 주기, 초 (60 이상, 0=86400) | `AT+WGRPREKEY?` (SoftAP 실행 중만) | `AT+WGRPREKEY=s` | 즉시 — 시작마다 다시 보냄 |

- **채널 전환(CSA)**: SoftAP 실행 중에 같은 국가의 다른 채널을 고르면 "지금 채널 전환 (CSA)" 버튼이 나타납니다.
  재시작 대신 `AT+WSIO="CSA",<비콘 수>,<채널>`으로 root가 트리와 함께 연결을 유지한 채 옮기고, 새 채널은 다음 시작용으로
  저장됩니다(admin, 비콘 수 확인 대화상자; 기본 hop당 3비콘, 최소 15).
- **루트 flash의 트리 설정**: 저장 / 저장값 불러오기 / 모두 초기화 (`AT+WSIOCFG="save|load|reset"`, admin). 초기화는 이
  모듈에 저장된 노드 키도 지우므로 경고와 확인을 거칩니다. 트리 키 `bcn_mcs_root`(비콘 MCS 0..7, 10)와
  `fc_reap_root_s`(fast connect 복원 만료, 65535 = 빌드 값 240초)는 같은 화면의 설정 행입니다.
- root의 heap·최소 heap(`AT+WSIOSTAT?`, 인터페이스 화면의 root 줄)과 hop-1 노드별 root 측 RSSI·SNR·MCS(`AT+WSTAINFO`, 노드
  표의 "루트 측" 열과 노드 상세)는 각각 60초 / 300초마다 읽습니다(제어 → 노드 폴링에서 변경, 0 = 끔; root 내부 조회라
  방송 없음). 테스트 빌드 노드의 **현장 진단**(상향 끊김 횟수·마지막 끊김 사유·최소 heap, 부모 선택 점수 — CTRL STAT /
  SCINFO)은 노드 상세에서 버튼을 누를 때만 조회합니다. root의 RX_DROP / TREE_FAIL 이벤트는 이벤트 센터에, TX_RESULT는
  보내기 작업의 행에 표시됩니다.

- **fast connect**: 펌웨어 기본은 꺼짐이고, Canopy 가 관리하는 root 는 이 설정을 끄지 않는 한 켜져 있습니다. Canopy
  설정 기본값이 1 이라 Start 가 SoftAP 를 올리기 전에 root 의 값을 맞춥니다(0 을 적용하면 `root_conf.json` 에
  남아 그 뒤의 시작도 끔). root 가 거부하거나 답하지 않아도(옛 펌웨어) 시작은 계속되고, 콘솔과 이벤트 센터에 남습니다.

- 저장한 값은 `<data_dir>/root_conf.json`(`0600`, 비밀번호 포함)에 남아 **설정 파일 `[root]` 보다 우선**합니다.
  시작/재시작(SoftAP)과 Canopy 재시작 후에도 그대로 쓰입니다(서비스는 `/etc` 를 쓸 수 없음 — `ProtectSystem=full`).
  "저장값 삭제" 를 누르면 다시 `[root]` 를 씁니다.
- 다음 시작에 적용될 항목을 바꾸면 적용 결과 창에서 바로 **SoftAP 재시작**을 고를 수 있습니다(트리 전체 재접속).
  SoftAP 가 꺼져 있으면 아무것도 보내지 않고 저장만 하며 다음 시작 때 보냅니다.
- **재부팅 후에도 설정대로**: root 가 스스로 올라오면(리셋·전원 복귀·fast connect 복원의 `ROOT_UP` 후 약 2 초 +
  `AT+WSIO?` 확인, 또는 Pi 재부팅 후 Canopy 가 이미 실행 중인 root 에 연결) 저장된 실행 중 설정(BSS max idle, 최대
  스테이션, 인증 제어, MCS/레이트 컨트롤, TX 파워 — 저장한 것만)을 Start 없이 한 번 다시 보냅니다. 보낸 명령과 거부는
  콘솔과 이벤트 센터(`root_settings`)에 남고 비밀번호는 남지 않습니다. SSID·보안·주파수·국가가 저장값과 다르면
  재시작하지 않고 경고(이벤트 + 루트 AP 탭 배너, 재시작 버튼)만 띄웁니다.
- **SoftAP 자동 시작**(`[root] auto_start = 1` 기본, 루트 AP 탭 스위치로 끌 수 있음): 루트가 SoftAP 없이
  올라오면(`fc clear` 후 리셋처럼 fast connect 기록이 없는 부팅 — `+BOOT`, 또는 Canopy 연결 시 `AT+WSIO?` 에 SoftAP
  없음) 마지막 의도가 "시작"(Start 성공 또는 SoftAP 가 올라와 있는 것을 본 적 있음)이면 `auto_start_after_s`(20 초,
  fast connect 복원이 먼저) 뒤 Start 와 같은 명령으로 올립니다. 운영자가 **Stop** 한 경우만 정지 상태로 둡니다(의도는
  `root_conf.json` `"desired"` 에 저장 — Canopy 재시작·루트 재부팅에도 유지). 설정이 없으면 critical 이벤트, 연속
  3 회 실패면 critical 이벤트 후 30 분마다 재시도, FOTA 체인 중엔 미룸. 결과는 이벤트 센터 `root_auto`.
- 주파수는 선택한 국가의 S1G 채널 표(채널 번호 · 중심 주파수 · 대역폭)에서 고릅니다. 표는 루트 펌웨어의
  `umac/umac_s1g_channel.c` 에서 `tools/gen_channels.py` 로 만든 것이라 루트가 받는 채널과 같습니다(펌웨어 표가 바뀌면 다시
  생성). 표에 없는 기존 값만 "직접 입력" 으로 보입니다. 국가를 바꾸면 채널 목록도 바뀝니다.
- 샘플 root(cli)는 SoftAP 가 빌드 설정(wifi_user_config.h)과 NVS 를 따르고 콘솔에 SoftAP/Wi-Fi 명령이 없어 이 탭이
  읽기 전용("사용 불가")입니다.
- 백업은 마스킹(기본) 시 저장 비밀번호를 `****` 로 내보내고, 그 백업을 복원해도 여기 비밀번호는 유지됩니다.

### 설정 계산기(플래너)

트리 규모(노드·홉·릴레이)와 함께 **타이밍에 영향을 주는 모든 값**을 넣을 수 있습니다: 루트 쪽(루트 BSS max idle ×
재시도, 하트비트, 비콘 늘림)과 노드 쪽(보고 분산, keep-alive 최대, 비콘 손실 최소, 릴레이 비콘 간격, 릴레이 BSS max idle,
트리 상실, 업링크 죽음 판정 재전송 수 — "노드" 표시: 노드 빌드/NVS 값이라 여기서 설정되지 않고 계산에만 씀), 그리고 상황
가정(루트 꺼진 시간, 루트 부팅·홉당 재접속 — "추정"). 기본값은 설정 키 표의 기본값으로 채워집니다.

결과 아래 **시간표**(SVG)가 입력을 바꿀 때마다 다시 그려집니다: 루트 재시작(꺼짐 → SoftAP 다시 뜸 → 비콘 손실 판정 또는
fast connect 로 유지 → 홉별 재접속 → 마지막 보고, acked 재전송과 업링크 죽음 판정), 부모 상실(비콘 손실 → 다른 부모 → 트리
상실 전 채널 검색), 노드 침묵(릴레이/루트가 끊음 → 루트 표에서 빠짐). 공식은 펌웨어 그대로(`canopy/plantime.py`, 출처는
`docs/api.md` "Planner")이고, 펌웨어가 정하지 않는 시간(부팅, 재접속)은 `~` 와 점선으로 추정임을 표시합니다.

### 용어

화면 전체에서 한 개념에 한 용어를 씁니다(설정 → 용어집에도 같은 표가 있습니다).

| 용어 | 뜻 |
|---|---|
| 루트 (root) | 트리의 꼭대기: 호스트(Pi)에 붙은 SoftAP. 모든 보고가 모이고 Canopy 가 명령을 보내는 곳. |
| 릴레이 (relay) | 업링크(STA)와 자식을 받는 SoftAP 를 함께 가진 노드. MAC 이 둘(STA, SoftAP) — 설정 → 릴레이 MAC. |
| 노드 (node) | 루트를 뺀 트리의 장치(릴레이와 리프). STA MAC 으로 구별. |
| 리프 (leaf) | SoftAP 가 없는 노드: 자식이 없음. |
| 홉 (hop) | 루트까지의 단계 수. 루트에 바로 붙은 노드 = 1. |
| 부모 / 자식 | 노드가 접속한 SoftAP 의 주인이 부모, 그 SoftAP 에 붙은 노드가 자식. |
| SoftAP | 노드나 루트가 여는 AP. 자식이 여기에 접속. |
| 스테이션 | SoftAP 에 붙은 노드(그 SoftAP 입장에서). |
| 업링크 / 다운링크 | 부모 쪽(루트 방향) 링크 / 자식 쪽 링크. |
| 비콘 손실 | 부모 비콘을 일정 시간 못 들어 부모를 잃었다고 판단하는 것. |
| 트리 상실 (tree lost) | 부모 후보 없이 오래 떨어져 있어 모든 채널을 검색하는 것. |
| 보고 (report) | 노드가 루트로 보내는 상태(홉, 부모, RSSI, 버전…). 링크 이벤트 뒤와 주기마다. |
| 폴링 (poll) | 루트가 노드에 물어서 정보를 받는 것(노드 표 읽기, 노드 정보 질의). |
| ACK 업링크 | 업링크 프레임을 루트가 ACK 하고, 못 받으면 다시 보내는 방식. |
| keep-alive | 조용한 노드가 부모에게 살아 있음을 알리는 짧은 프레임. |
| BSS max idle | SoftAP 가 소식 없는 스테이션을 끊기까지의 시간(주기 × 재시도). |
| fast connect (FC) | SoftAP 와 스테이션을 flash 에 보관해 리셋 뒤 재접속 없이 복원하는 기능. |
| 인증 제어 (DAC) | 노드들의 접속을 시간에 흩어 받는 SoftAP 기능. |
| 신뢰 브로드캐스트 | 릴레이가 홉별 창에서 다시 전달하는 브로드캐스트(사본, 중복 제거). |
| 레벨 슬롯 | 홉마다 정해진 전달 창(W). FOTA 와 신뢰 브로드캐스트가 씀. |
| 릴레이 슬롯 | 릴레이마다 하나씩 주는 FOTA 전달 슬롯. |
| 패스 | FOTA 이미지 전체를 한 번 브로드캐스트하는 것. |
| 보충 | 패스 뒤 노드마다 빠진 청크를 유니캐스트로 채우는 단계. |
| 집계 | FOTA 뒤 노드들의 펌웨어 버전(FWID)을 모아 결과를 확인하는 단계. |
| MCS / 레이트 컨트롤 | MCS: 전송 속도 단계(높을수록 빠르고 약함). 레이트 컨트롤: 링크에 맞춰 자동으로 고름. |
| CTRL | 노드로 보내는 제어 프레임(ping, 재부팅, light 등). |
| 노드 정보 (SDK) | 앱과 무관하게 SDK 가 답하는 노드 정보와 제어(재부팅, clean, MCS). |
| 미확인 부모 (? ..) | 자식이 보고한 부모 SoftAP MAC 이 아는 노드와 연결되지 않은 것. |
| 모니터 전용 | Canopy 앱이 없는 노드: 보기만 하고 CTRL·전송·FOTA 대상이 아님. |
| online / stale / 끊김 | 마지막 보고가 보고 주기의 3배 안 / 3배 넘음 / 6배 넘음. |
| 다음 시작 | SoftAP 가 다음에 시작(시작/재시작, 리셋)할 때 적용되는 설정. |
| 노드 설정 | 각 노드의 빌드/NVS 값. 루트가 노드에 설정할 수 없어 설정 화면에 없음. |

## 3. 포트

기본 **8090**. 8080 은 다른 호스트 프로그램 몫으로 비워 둡니다. 바꾸려면 `--port N` 으로 다시 실행하거나
`/etc/nrc-canopy.conf` 의 `[server] port` 를 고치고 `sudo systemctl restart nrc-canopy`.

`[auth] mode = none`(기본)이면 API 에 인증이 없습니다 — 열린 망에서는 `mode = basic` 으로 로그인을 켜거나
`bind = 127.0.0.1` + SSH 터널을 쓰세요(설정 파일 주석 참고).

## 4. sim 모드 (하드웨어 없이)

```sh
sudo ./nrc-canopy-install.sh --sim --enable                  # 서비스로: 가상 30대 트리
python3 -m canopy --sim                                      # 또는 설치 없이 이 디렉터리에서 (http://127.0.0.1:8090/)
```

`--sim` 은 설정에 `adapter = sim`, `[canopy] period = 15` 를 씁니다. 실제 root 로 바꿀 때는
`--iface …` 로 다시 실행하면 됩니다(period 15 도 지워짐).

시뮬레이터는 프로세스 안에서 도는 ATCMD root(`canopy/sources/atroot.py`)를 `at_uart` 어댑터의 파싱·요청 코드 뒤에
두고(`canopy/sources/atsim.py`), 그 아래에 가상 다중 홉 트리를 둡니다.
- 링크는 시뮬레이터 것입니다: 어댑터의 `open`, `close`, `relink`, `_write_line`, `send_data`(자체 raw 경로,
  `AT_DRAIN_S` 대기 없음), `_link_up` 을 바꿔 쓰므로 시리얼 리더의 바이너리 건너뛰기 경로와 데이터 모드 쓰기
  (`AT+WSIOSEND` 뒤 바이트)는 검증되지 않습니다. 트리는 root 재부팅 뒤에도 늘 hex 로 답합니다(실제 root 는 재부팅 뒤
  호스트가 `AT+WSIORXMODE=1` 을 다시 줄 때까지 바이너리 RX 모드).
- 노드 수: `--sim-nodes N`(기본 30, 2..200, root 포함) 또는 설정 `[canopy] sim_nodes`.
- 노드마다 보고 주기(`period`, `--sim` 에서 15 s)마다 LINKSTAT 를 보내고, 가끔 로밍·재부팅하며, 몇 대는 끊기거나
  다른 앱을 돌리고, 한 대는 Canopy 모듈 없이 빌드된 노드입니다.
- 지금의 AT 문법만 쓰므로 폴링, 노드 정보·제어, 부모 지정, Send, 설정, root 시작/정지/재시작, FOTA 체인(AT 링크 경유),
  Root FOTA(`AT+WSIOFWUP`)를 그 명령과 응답 그대로 돌려 볼 수 있습니다.
- root 재부팅: `POST /api/sim/rootreboot`(또는 `ATZ`, root 펌웨어 업데이트). 트리가 끊겼다가 홉 순서로 다시 붙습니다.
- 단순화한 것(무선 모델 없음, alert 없음 등)은 `atsim.py` 의 docstring 에 있습니다.

## 5. 업데이트 / 제거

```sh
git pull   # 또는 새 SDK 의 host/ 를 복사
sudo ./nrc-canopy-install.sh                     # 업데이트: 프로그램만 교체, 실행 중이면 재시작
sudo ./nrc-canopy-install.sh --uninstall         # 제거: 서비스·프로그램·실행 파일
```

제거해도 `/etc/nrc-canopy.conf` 와 `/var/lib/nrc-canopy`(사용자·녹화·이력)는 남깁니다. 완전히 지우려면 그 둘을
직접 지우세요. 설치된 빌드는 `/usr/local/lib/nrc-canopy/BUILD`(NRC_MACSW 커밋)로 확인합니다.

## 7. 시험 (하드웨어 없음)

```sh
python3 -m unittest discover tools               # 이 디렉터리에서, 443개
```
