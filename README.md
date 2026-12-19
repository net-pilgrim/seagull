# Seagull

Seagull is a free and open-source (GPL) **multi-protocol traffic generator**
test tool. Originally aimed at IMS protocols — a natural complement to
[SIPp](http://sipp.sourceforge.net) — it drives functional, load, endurance,
stress and performance tests for almost any protocol.

This tree is Seagull **1.8.4** — upstream 1.8.2 modernized to build and run on
current systems:

- a **CMake** build (C++11, no `-fpermissive`; legacy ksh `build.ksh`/`build.conf` removed);
- compatibility fixes for modern `g++` and `clang++`;
- optional **YAML** scenarios, configs and dictionaries (`-DSEAGULL_WITH_YAML=ON`, via `libyaml`), with converted `.yaml` siblings for all bundled examples and an `xml2yaml` converter;
- native kernel **SCTP** and simulated **M3UA/SCCP/SCTP** transport modes;
- portable, multi-arch **Docker** images (Ubuntu & Alpine/musl) and **Docker Compose** demos;
- all helper scripts converted from ksh to `bash` (no ksh dependency remains).

Upstream project & documentation: http://gull.sourceforge.net/

---

## What gets built

| Artifact | Type | Purpose |
|---|---|---|
| `seagull` | executable | the traffic generator |
| `libtrans_ip.so` | plugin | TCP/UDP transport |
| `libparser_xml.so` | plugin | XML message parser |
| `libparser_h248.so` | plugin | H.248 parser |
| `libparser_msrp.so` | plugin | MSRP parser |
| `lib_generalmethods.so` | plugin | general helper methods |
| `libtrans_iptls.so` | plugin | TLS transport (OpenSSL) |
| `lib_crypto.so` | plugin | MD5 / AKAv1-MD5 digest-auth methods (OpenSSL) |
| `csvextract`, `csvsplit` | tools | CSV post-processing of stats |
| `xml2yaml` | tool (optional) | XML-to-YAML converter (`-DSEAGULL_WITH_YAML=ON`) |

Plugins are loaded at runtime via `dlopen` (by file name, resolved through
`LD_LIBRARY_PATH`).

Optional / not built by default: YAML support (`-DSEAGULL_WITH_YAML=ON`,
enabled in the Docker images), `libtrans_octcap.so` (proprietary HP OpenCall
TCAP SDK — see below), and the Java synchro library (needs a JDK).
`libtrans_extsctp.so` is not built at all: it targets the obsolete userland
sctplib/socketapi stack — use native kernel SCTP in `libtrans_ip.so`
(`init-args="type=sctp"`) instead.

---

## Build from source

**Prerequisites:** a C++ compiler, CMake, Make, flex, bison and the OpenSSL
development headers.

```bash
# Debian / Ubuntu
sudo apt-get install g++ make cmake flex bison libssl-dev
# Alpine
apk add build-base cmake flex bison openssl-dev
```

Without OpenSSL headers, configure with `-DSEAGULL_WITH_OPENSSL=OFF` to skip
`libtrans_iptls.so` and `lib_crypto.so`.

**Build:**

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

Binaries and plugin libraries land in `build/bin/`. Quick check:

```bash
./build/bin/seagull            # prints "Version tool : 1.8.4" and the syntax
```

**Install (optional):**

```bash
sudo cp build/bin/* /usr/local/bin/
```

### Optional: HP OpenCall TCAP transport

`libtrans_octcap.so` binds the proprietary HP OpenCall SS7/TCAP stack and is
off by default. Enable it only where the SDK is available:

```bash
cmake -S . -B build -DSEAGULL_WITH_OCTCAP=ON -DOC_ROOT=/path/to/OpenCall
cmake --build build -j
```

It requires `<OC_ROOT>/include` and `libntl`/`libTTL`/`libTTLBase` under
`<OC_ROOT>/lib`; configuration fails fast with a clear message otherwise.

### Optional: Java synchro library

`library-java-synchro/` is the Java side of the "synchro" control link used by
the `synchro-env` examples (protocol and API described in its `README.txt`).
It needs a JDK, so it is off by default:

```bash
cmake -S . -B build -DSEAGULL_WITH_JAVA_SYNCHRO=ON
cmake --build build -j          # -> build/java-synchro/*.class
```

Its standalone `Makefile` still works too (`cd library-java-synchro && make`).

### Optional: YAML scenarios and configs

Pass `-DSEAGULL_WITH_YAML=ON` (needs `libyaml-dev` / `yaml-dev`; enabled by
default in the Docker images) to accept `.yaml` / `.yml` files alongside `.xml`
in `-conf`, `-dico`, and `-scen` (including mixed XML + YAML in the same run):

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DSEAGULL_WITH_YAML=ON
cmake --build build -j
```

Each element is a single-key map (`tag: ...`). Attributes are scalar keys;
ordered child elements live in a sequence under `body:` (or directly as a
sequence when an element has no attributes), and `CDATA` accepts a scalar block:

```yaml
scenario:
  - traffic:
      - send:
          channel: channel-1
          body:
            - command:
                name: SAR
                body:
                  - avp: { name: Origin-Host, value: seagull }
```

This also builds `build/bin/xml2yaml` to convert existing XML files:

```bash
./build/bin/xml2yaml input.xml output.yaml
./build/bin/xml2yaml --verify input.xml    # convert & assert identical C_XmlData tree
```

Pre-converted `.yaml` siblings for all bundled example configs, dictionaries,
and scenarios are included alongside the `.xml` originals under `exe-env/` (and
`generator-control/remote-ctrl.yaml`).

---

## TLS transport

`libtrans_iptls.so` wraps the IP transport in OpenSSL. Point the transport at
it and pass the certificate, key and key password as `init-args`:

```xml
<define entity="transport" name="trans-1"
        file="libtrans_iptls.so"
        create_function="create_ciptlsio_instance"
        delete_function="delete_ciptlsio_instance"
        init-args="method=SSLv23;cert_chain_file=cert.pem;private_key_file=key.pem;passwd=secret">
</define>
```

`method=SSLv23` negotiates the best protocol both ends support (with OpenSSL 3
it maps to `TLS_method`, so TLS 1.2/1.3).

> **Known limitation — the in-place upgrade path does not carry traffic.**
> `secure=no` starts the channel in the clear (verified: CER/CEA plus SAR/SAA
> all pass unencrypted). The `*-tls-no-secure` scenarios then request an upgrade
> mid-dialogue via `<transport-option value="secure-mode">`; the TLS handshake
> does start, but the client immediately re-sends its CER, which the server —
> whose init scenario has already completed — rejects as an unexpected message
> and closes the channel, so no SAR/SAA traffic follows. This behaviour is in the
> original 2006 code and is not an OpenSSL 3 regression; root-causing it was out
> of scope here. Use TLS from connect time (i.e. without `secure=no`).

Ready-to-use configs ship with the Diameter example environment:

```bash
cd exe-env/diameter-env/run
./start_server_tls.sh        # terminal 1
./start_client_tls.sh        # terminal 2
```

Both configs carry placeholder `cert_chain_file=xxx;private_key_file=yyy;
passwd=zzz` values — replace them with a real key pair first, e.g.:

```bash
openssl req -x509 -newkey rsa:2048 -keyout key.pem -out cert.pem \
        -days 365 -subj /CN=seagull -passout pass:secret
```

---

## Running

Ready-made example environments live under `exe-env/<proto>-env/`
(`diameter`, `sip`, `radius`, `h248`, `msrp`, `http`, `xcap`, `dcc`, `mbi`,
`synchro`, `tcap-ip`, and more). Each has `config/`, `scenario/` and `run/`.

Typical local run — start a server in one terminal and a client in another:

```bash
export LD_LIBRARY_PATH=/usr/local/bin       # so the plugins are found
cd exe-env/diameter-env/run
./start_server.sh        # terminal 1
./start_client.sh        # terminal 2
```

Or invoke `seagull` directly:

```bash
seagull -conf conf.xml -scen scenario.xml -dico dictionary.xml \
        -log run.log -llevel ET
```

> **Interactive vs. background:** by default Seagull runs in the foreground
> with a live stats display and keyboard control, which needs a real terminal.
> For non-interactive/scripted runs add `-bg` (background mode). Note that
> `-bg` daemonizes, so it is not suitable as a container's main process — see
> the Docker section.

---

## Docker

A multi-stage, architecture-neutral image builds from source and ships only the
binaries, plugins and the bundled example environments.

```bash
# build
docker build -t seagull .

# multi-arch
docker buildx build --platform linux/amd64,linux/arm64 -t seagull .

# print the command syntax
docker run --rm seagull

# run YOUR scenario (mount configs; publish the port if acting as a server)
docker run --rm -v "$PWD:/work" -w /work -p 3868:3868 seagull \
    -conf conf.xml -scen scen.xml -dico dico.xml -log out.log -llevel ET
```

The image runs as a non-root user; binaries and plugins are in `/usr/local/bin`
with `LD_LIBRARY_PATH` preset. Because Seagull's interactive mode needs a TTY,
add `-it` when running the bundled foreground example scripts.

### Running unprivileged

Seagull only needs ordinary TCP/UDP sockets, so it runs fully locked down — as a
non-root user, with every Linux capability dropped, no privilege escalation, and
a read-only root filesystem (a writable `/tmp` is the only requirement, for logs
and stat CSVs):

```bash
docker run --rm \
    --user 10001:10001 \
    --cap-drop ALL \
    --security-opt no-new-privileges \
    --read-only --tmpfs /tmp \
    -v "$PWD:/work:ro" -w /work -p 3868:3868 seagull \
    -conf conf.xml -scen scen.xml -dico dico.xml -log /tmp/out.log -llevel ET
```

The Compose demo below already applies all of these to both services.

### Alpine (musl) image

A smaller Alpine/musl variant is provided via `Dockerfile.alpine` (~24 MB vs
~123 MB for the Ubuntu image):

```bash
docker build -f Dockerfile.alpine -t seagull:alpine .
docker run --rm seagull:alpine
```

The source builds cleanly against musl libc; both images pass the Diameter
end-to-end test.

---

## Docker Compose demo

`docker/diameter-demo/` starts **two Seagull containers** — a `server` and a
`client` — that exchange Diameter traffic (CER/CEA capabilities handshake, then
a stream of SAR → SAA) over the Compose network:

```bash
cd docker/diameter-demo
docker compose up --build        # Ctrl-C to stop
docker compose down
```

The client dials the server by its Compose service name (`server:3868`) —
Seagull resolves hostnames, so no static IPs are needed. Each service runs in
the foreground with `tty: true` (so the stats display initializes), and the
client waits on a healthcheck of the server's listener before connecting. Watch
either container's output for the live per-second call counters.

---

## TCAP over SCTP (simulating TCAP without an SS7 stack)

Seagull's `libtrans_octcap.so` binds a *real* SS7/TCAP stack (HP OpenCall) and
is off by default. But the bundled `tcap-ip` example already carries genuine
TCAP PDUs (encoded by the `tcap-ip-v1` dictionary) over an ordinary socket — so
the SS7 lower layers can be *simulated* by any stream transport.

To make that transport **native Linux (kernel) SCTP**, the `libtrans_ip`
transport accepts `init-args="type=sctp"` (alongside `tcp`/`udp`). It uses a
one-to-one SCTP socket — the same stream API as TCP — so no extra libraries are
needed, only the in-kernel `sctp` module (which auto-loads on first use).

```xml
<define entity="transport" name="trans-1" file="libtrans_ip.so"
        create_function="create_cipio_instance"
        delete_function="delete_cipio_instance"
        init-args="type=sctp"></define>
```

A ready-to-run demo of two containers exchanging **TCAP over SCTP** lives in
`docker/tcap-sctp-demo/` (same unprivileged hardening as above; the server
readiness check reads `/proc/net/sctp/eps`):

```bash
cd docker/tcap-sctp-demo
docker compose up --build
```

You can confirm the wire is really SCTP with `cat /proc/net/sctp/assocs`
inside either container (or `ss -S` on a host build).

### A real SIGTRAN wire: TCAP over M3UA/SCCP/SCTP

TCAP directly over SCTP (above) is convenient but skips the SS7 adaptation
layers. In a real SIGTRAN stack the layering is:

```
TCAP → SCCP → M3UA → SCTP → IP
```

The `libtrans_ip` transport can emulate those layers with
`init-args="type=m3ua"`: it wraps every (byte-encoded) TCAP PDU in a real
**M3UA DATA** message carrying an **SCCP UDT** whose data is the TCAP, and sends
it over kernel SCTP; the receiver strips M3UA/SCCP before the TCAP decoder runs.
No proprietary SS7 stack (OpenCall) is involved — the lower layers are stubbed.

```xml
<define entity="transport" name="trans-1" file="libtrans_ip.so"
        create_function="create_cipio_instance"
        delete_function="delete_cipio_instance"
        init-args="type=m3ua;opc=1;dpc=2;called-ssn=8;calling-ssn=8"></define>
```

Optional `init-args` parameters for `type=m3ua`:
- `opc`, `dpc`: M3UA originating/destination point codes (`0`–`4294967295`; defaults `1`, `2`).
- `ssn`: sets both SCCP called and calling SSN (`0`–`255`; default `8` / MAP).
- `called-ssn`, `calling-ssn`: override called/calling SSN individually (`0`–`255`).

Demo (two unprivileged containers, IANA M3UA port 2905):

```bash
cd docker/tcap-m3ua-demo
docker compose up --build
```

The SCCP UDT length field limits a TCAP PDU to 255 bytes — sufficient for the
tcap-ip example dialogues. This is an emulation for lab/simulation use, not a
conformant STP.

---

## Repository layout

```
.github/workflows/      CI: build & push the container images to ghcr.io
CMakeLists.txt          CMake build (targets, flags, optional OpenCall TCAP / JDK)
Dockerfile              multi-stage container image
docker/diameter-demo/   docker compose demo (two containers, Diameter/TCP)
docker/tcap-sctp-demo/  docker compose demo (TCAP over SCTP)
docker/tcap-m3ua-demo/  docker compose demo (TCAP over M3UA/SCCP/SCTP)
exe-env/<proto>-env/    ready-to-run example environments per protocol
common/ generator-*/    Seagull core (C++ sources, per-module directories)
protocol-*/ *-frame/    protocol framing / codecs
library-trans-*/        transport plugins (ip, tls, octcap, legacy extsctp)
library-parser-*/       message parser plugins (xml, h248, msrp)
library-crypto/         digest-auth external methods (MD5, AKAv1-MD5/Milenage)
library-java-synchro/   Java client for the synchro control link
xml-parser/             XML parser (flex/bison -> C_XmlData)
yaml-parser/            optional YAML parser (libyaml -> C_XmlData)
tool-csv*/              csvextract / csvsplit source
tool-xml2yaml/          XML-to-YAML converter (optional, SEAGULL_WITH_YAML)
tests/                  unit & end-to-end checks (M3UA, branching, YAML)
stats-scripts/          post-processing / plotting helpers (bash)
```

---

## Roadmap / TODO

Possible next steps for the SIGTRAN / TCAP simulation:

- [ ] **M3UA ASP state machine** — add the ASPUP/ASPUP-ACK and ASPAC/ASPAC-ACK
      handshake before sending DATA, so the `type=m3ua` transport can
      interoperate with a real M3UA peer or Signalling Gateway (today it goes
      straight to DATA, which only works Seagull-to-Seagull).
- [ ] **Extended SCCP addressing** — OPC, DPC and called/calling SSN are
      configurable via `init-args`; SCCP routing indicator, embedded SCCP point
      codes, Global Title (GT), and MTP3 NI/MP/SLS remain fixed.
- [ ] **Larger TCAP PDUs** — use SCCP XUDT (or segmentation) so payloads can
      exceed the 255-byte UDT data-length limit.
- [ ] **SCTP tuning** — expose SCTP options (streams, `SCTP_NODELAY`, multihoming)
      via `init-args`. The retired `library-trans-extsctp` already implements the
      richer one-to-many / per-stream / association-notification API; porting it
      from userland sctplib to lksctp-tools (`libsctp-dev`, `<netinet/sctp.h>`)
      is mostly a matter of shimming its `ext_*` socket wrappers.
- [ ] **CI smoke test** — run the compose demos (Diameter, TCAP/SCTP, TCAP/M3UA)
      as an automated end-to-end check.
- [ ] **Faithful octcap stub** (stretch) — reimplement the OpenCall TCAP API
      (transaction + component sublayers) so the existing `octcap-env` ITU/ANSI
      scenarios run unmodified over the M3UA/SCCP/SCTP stack.

Nice to have, unrelated to SIGTRAN:

- [x] **YAML scenarios / configs** — added `C_YamlParser` (`yaml-parser/`,
      via `libyaml`) behind `-DSEAGULL_WITH_YAML=ON`, per-file `.yaml`/`.yml`
      dispatch in `C_Generator`, the `xml2yaml` converter (with `--verify`),
      and `tests/test_yaml.sh` (round-trip verifying all bundled XML files plus
      pure-YAML, mixed XML+YAML, and HTTP/CDATA runs).
- [x] **Fix the `check-value` look-ahead/look-back branching** — widened
      `T_exeCode` with `E_EXE_MIN`/`E_EXE_MAX` sentinels, fixed `E_EXE_ERR_BRANCH_EXP`
      handling and bounds checking in `C_Scenario`, and added an end-to-end
      scenario (`exe-env/diameter-env/scenario/branch.{client,server}.xml`,
      `tests/test_branch.sh`).
- [x] **Work through clang's `-Woverloaded-virtual`** (18 hits) — all 18 hits
      came from `C_Socket::_open` (a non-polymorphic helper called only via
      `C_Socket::_open(...)`) being marked `virtual` and hidden by
      `C_SocketListen`/`C_SocketServer`/`C_SocketClient::_open`; made
      `C_Socket::_open` non-virtual (0 clang `-Woverloaded-virtual` warnings).

## License

Seagull is distributed under the **GNU General Public License, version 2**
(see [LICENSE.txt](LICENSE.txt)).
© 2006 Hewlett-Packard Development Company, L.P.
