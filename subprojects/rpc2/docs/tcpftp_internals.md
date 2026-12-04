# TCPFTP Internals

## Background

In base RPC2, an SFTP file transfer streams its bytes through the *in-RPC2*
SFTP loop (see [SFTP Internals](sftp_internals.md)): the transmitting
application process (Venus on a client, `codasrv` on a server) reads the file,
segments it into **SFTP_DATA** packets, and drives the windowed
acknowledgement protocol on an LWP thread. The byte movement therefore happens
in the application process, consuming its CPU and an LWP for the duration of
the transfer.

TCPFTP offloads the byte movement out of the application process and onto the
*codatunnel* daemon (`codatunneld`), the forked `libuv` + `gnutls` daemon that
already carries every RPC2 packet over the end-to-end TLS tunnel between a
client and a server. The SFTP *side effect* still travels with the RPC, but
only its **control** payload rides in the request body: a single 8-byte
correlation cookie. Everything else — file identity, tag, direction, offset,
length, and any in-VM buffer — is resolved locally at each end from its own side
effect descriptor, so it never crosses the wire. The cookie is the one value
that pairs the two daemon registrations for a single transfer.

There are thus two channels in play, exactly as in plain SFTP:

- The **RPC2 channel**, used for the control RPC, the retransmissions and
  BUSYs, and — in TCPFTP mode — the 8-byte cookie that starts the transfer.
- The **codatunnel channel**, the daemon-to-daemon TLS tunnel, which now also
  carries the file bytes (previously it carried only encapsulated RPC2
  packets).

The motivation is isolation and scalability: the heavy pread/pwrite loop runs
in the daemon's event loop rather than in the application process, and the
daemon's one-chunk-in-flight discipline is the transfer's backpressure.

## Capability negotiation

TCPFTP is an opt-in-by-capability, not opt-in-by-call. It is always compiled
into `libse`; the only runtime requirement is a running `codatunneld`. The
capability is negotiated in the RPC2 bind handshake, in the `Flags` field of
the packet header:

- `TCPFTP_CAPABLE 0x20`. Set on outgoing packets by a peer whose local
  `codatunneld` is running. The upgrade is opt-in via the `RPC2_TCPFTP` env
  var, read once in `RPC2_Init` (`rpc2b.c`) into the `rpc2_tcpftp` global; it
  is off by default (and when the var is `0`/`false`/`no`/`nada`), so a peer
  only ever advertises the capability when the operator has enabled it **and**
  its daemon is running.
- `TCPFTP_PIGGY_CAPABLE 0x40`. A build-level capability: this peer
  understands the piggybacked file wire format (a whole file in the packet
  body, `SFTP_PIGGY`/`TCPFTP_PIGGY` in `SEFlags`). It is advertised under
  exactly the same condition as `TCPFTP_CAPABLE` and negotiated with the same
  Init1 → Init2 echo, setting `CE_TCPFTP_PIGGY 0x4` on both ends. The piggy
  *send* paths check the negotiated flag (receive paths do not: accepting a
  piggybacked file is always safe); a pre-piggy peer neither sets nor echoes
  the bit (unknown header bits are ignored), so a mixed-version pair
  automatically falls back to the daemon-only path.
- The **initiating** end must be able to open the daemon-to-daemon channel:
  `rpc2_tcpftp_capable_initiator()` is `rpc2_tcpftp_capable()` ANDed with
  `!codatunnel_is_server()`. A `codasrv` codatunneld is server-mode — it only
  accepts tunnels, it never initiates one (see `codatunnel_fork` /
  `codatunneld`), so a server-initiated RPC (directory resolution is the
  common case) must not negotiate TCPFTP: the transfer would have no active
  peer channel and the side effect would block forever. Venus initiates, so
  client-to-server offload is unaffected.
- On the client, the bit is set on **INIT1** before the bind is sent
  (`rpc2a.c`). On the server, when it sees the bit on the client's **INIT1**
  and is itself capable, it marks the connection
  `CE_TCPFTP 0x2` (a per-connection flag in `struct CEntry`) and echoes the
  bit back on **INIT2** / the 3-way-get exchange. On the initiating end, the
  symmetric check marks the connection when the server echoes the bit.
- Once a connection is `CE_TCPFTP`, every subsequent outgoing packet on it is
  stamped with `TCPFTP_CAPABLE`: in `rpc2_SendReliably` (`packet.c`) for the
  single-connection path and in `mrpc_SendPacketsReliably` (`multi1.c`) for the
  MultiRPC path.
- The SFTP side effect reads the negotiated flags at connection setup:
  `SFTP_Bind2` (client) and `SFTP_NewConn` (server) copy
  `(ce->Flags & CE_TCPFTP)` into `se->TcpFtp` and
  `(ce->Flags & CE_TCPFTP_PIGGY)` into `se->TcpFtpPiggy`; the standalone
  TCPFTP side effect caches the same flag in
  `TCPFTP_Entry.PiggyNegotiated`. The shared per-connection offload state
  lives in `se->TcpFtpState` (see `sftp.h`).

A connection that is not `CE_TCPFTP` (old peer, or no daemon running) simply
never sets the bit and the SFTP side effect takes its normal in-process path;
there is no per-transfer negotiation.

## Wire format

On a connection that negotiated TCPFTP, the SFTP side effect marks the request
with a new side effect flag and appends the correlation cookie to the body:

- `SFTP_TCPFTP 0x40` in `Header.SEFlags`. Its comment in `sftp.h` is the
  authoritative description: *on RPC packets, an 8-byte codatunnel correlation
  cookie is appended immediately before the (optional) SFTP parms; the server
  reads it as the tail of the body after parms extraction*.
- The cookie block is a fixed 8 bytes for every supported form. The (de)
  serialization lives in `tcpftp_pack_param_block` /
  `tcpftp_unpack_param_block` (`tcpftp.h`, implemented so it can be unit-tested
  without a live connection or LWP context). The client appends it in
  `SFTP_MakeRPC1` via `sftp_append_cookie`; the server strips it in
  `SFTP_GetRequest`.

Note the server-side asymmetry: `sftp_ExtractParmsFromPacket` shrinks
`Header.BodyLength` but does *not* adjust `Header.SEDataOffset`, so the cookie
is located by measuring `BodyLength` alone and reading the last 8 bytes of the
body after the parms have been peeled off. The cookie rides in the body region
of the RPC packet on the RPC2 channel; it is the only TCPFTP-specific thing
that crosses the application-visible wire.

## Piggybacking small files

Offloading has a fixed cost: two daemon registrations, a control round trip
over the vside, and at least one TLS record per chunk. A file smaller than an
RPC2 packet does not amortize that cost, so — exactly as in classic SFTP — it
rides the RPC itself instead, and the daemon is not involved at all.

**Wire form.** With the piggy flag set, the file's bytes occupy
`Body[Header.SEDataOffset..Header.BodyLength)` with no per-file framing. The
flag is `SFTP_PIGGY`; `TCPFTP_PIGGY` is the same bit (`0x2`), so
`sftp_AddPiggy` — which sets the flag and `SEDataOffset` itself — works
unmodified in both side effects. The piggy flag and the 8-byte cookie are
**mutually exclusive on one packet** (bits `0x2` vs `0x40`): a packet carries
either a file region or the cookie. On the SFTP side effect the first RPC call
still carries the `[cookie][parms]` combo, so a client push piggyback happens
only on the second and later call; the first call's *reply* may still be a
fetch piggyback. A zero-byte file is a legal piggyback (empty region, flag
set), and `FILEBYINODE` is never piggybacked — only the daemon can `iopen` an
inode.

**Shared machinery.** The file is resolved through the vfile primitives
(`sftp3.c`: `sftp_vfile_size` / `sftp_vfile_read` / `sftp_vfile_write`, keyed
on `(descriptor, openfd, fd_offset)`), and the size decision uses
`tcpftp_reglen` — the same length a local daemon registration would report
(past the seek offset, capped at `ByteQuota` when positive, `0` for a sink) —
so a piggybacked file moves exactly what the daemon would. The client push
and the server fetch funnel into `sftp_vfile_piggy` (`sftp1.c`), which reads
the bytes into `GlobalJunk` and hands them to `sftp_AddPiggy`. Classic SFTP's
own `sftp_piggybackfilesize` (with its `EnforceQuota` gate) is untouched.

**The paths.**

- *Push piggyback* (client is source). `MakeRPC1` opens the file in source
  mode; if the registration length fits the request body it appends the bytes
  and returns without a daemon registration. A too-big file (`-2`) falls
  through to the registration below; a read error is `RPC2_SEFAIL4`. On the
  SFTP side effect this is gated on `SFTP_DoPiggy`, `SentParms` (never the
  first call) and `Tag != FILEBYINODE`; the standalone TCPFTP SE has no such
  gates.
- *Fetch piggyback* (server is source). `CheckSE` makes the same test *before*
  registering with the daemon: if the file fits an empty reply, the bytes are
  squirreled into a detached in-VM descriptor and appended to the RPC reply by
  `SendResponse` via `sftp_AddPiggy`. A miss falls through to the daemon
  registration, which opens its own fd. The SFTP side effect keeps the classic
  squirrel statuses (`LocalStatus = SE_SUCCESS`,
  `RemoteStatus = SE_INPROGRESS`); the standalone SE marks both `SE_SUCCESS`,
  since no daemon work is pending.
- *Push piggyback receipt* (server is sink). The client read its source file
  itself, so no daemon registration exists: `GetRequest` peels the region and
  `CheckSE` writes it to the sink. On the SFTP side effect that is simply the
  classic squirrel-write path, reached because `GotBlock == 0`.
- *Fetch piggyback receipt* (client is sink). The client pre-registered its
  sink with the daemon in `MakeRPC1` (and opened the sink file best-effort so
  it can write a piggybacked reply). When the reply carries the file,
  `MakeRPC2` writes the region to the sink — retrying the open if the
  best-effort one failed, since the daemon's own open (its registration)
  succeeded — then releases the now-useless daemon registration non-blocking
  (`codatunnel_file_unreg`); there is deliberately no `tcpftp_finalize`,
  because this SE handler runs on the io thread that demuxes the daemon's
  `CT_FILEDONE`, and waiting would deadlock it. That pre-register / unreg
  asymmetry is why a fetch piggyback still costs one (unused) daemon slot.

**Observability.** A piggybacked transfer shows up as a *missing*
`tcpftp_register_local` TLOG line (the daemon is not involved) and, on the SFTP
side effect, an increment of the `sftp_didpiggy` statistic.

## File registration: the app-to-daemon control plane

To move bytes over the tunnel, each end must hand its local `codatunneld` an
open file descriptor for the local file. This is the *control plane*, separate
from the byte *data plane*:

- The app calls `codatunnel_file_register(peer, addrlen, fd, offset, length,
  role, &cookie)` (declared in `codatunnel.private.h`; the only production
  caller is the TCPFTP/SFTP binding). The `fd` is delivered to the daemon over
  the local Unix "vside" pipe via `SCM_RIGHTS`, in the same datagram as the
  `CT_FILEREG` envelope. The caller keeps its own handle to `fd`; the daemon
  owns its `dup()`'d copy until the registration is released.
- The `CT_FILEREG` envelope carries a `ct_filereg` (see `ctp.h`):
  `cookie`, `role` (`CT_SOURCE` / `CT_SINK`), `flags` (the `CT_FILREG_DRIVER`
  bit), the tunnel `peer` address this transfer rides, and `offset` / `length`.
  `length` is the total file length on the source, or the expected byte count
  on the sink.
- `cookie` (8 bytes, host byte order over the vside) is the key of the daemon's
  shared file table (`cookie.c`), so both daemons of one transfer track the
  same registration. The app's matching cookie table (`cookie.c` on the
  application side) is what `codatunnel_file_wait` blocks on until the daemon
  pushes a terminal `CT_FILEDONE` back over the vside.

The side effect picks the role from `TransmissionDirection`:
`CLIENTTOSERVER` means this end is the **source**, `SERVERTOCLIENT` means the
**sink**. For an `FILEINVM` *sink*, the local file is an empty unlinked
temporary spool that the daemon `pwrite()`s; the side effect keeps that spool
fd open in `TcpFtpState.VmFd` so its finalize hook can seek + read the bytes
back into the in-VM buffer.

## The DRIVER bit, and which end drives

A single daemon only sees its own `FILEREG`, so it cannot tell on its own which
end registered first. The `CT_FILREG_DRIVER` bit resolves that. The RPC-server
side (the `CheckSE` path) is *always* the driver end — it passes the client's
cookie back through `*cookie` as-is (the "non-zero in, use as-is" convention),
and that single fact is what sets the bit.

That one bit drives both directions and keeps each end in the right posture:

| Direction       | Client end                  | Server end                    |
| --------------- | --------------------------- | ----------------------------- |
| **Push** (C→S)  | earlier `CT_SOURCE`         | driver `CT_SINK` — the puller  |
| **Fetch** (S→C) | earlier `CT_SINK`           | driver `CT_SOURCE` — the pump  |

- In a **push** (client to server), the server's sink is the *driver* and therefore
  drives the transfer by issuing `CT_TRANSFER_REQUEST`s; the client's source
  is *earlier* and sits passively, serving whatever it is asked for.
- In a **fetch** (server to client), the server's source is the *driver* and
  therefore starts the pump immediately (its sink pre-registered); the client's
  sink is *earlier* and stays passive.

The gate is applied in two places in the daemon: a `CT_SINK` issues a
follow-on `CT_TRANSFER_REQUEST` only if it is the `driver`; a `CT_SOURCE` answers a
`CT_TRANSFER_REQUEST` only if it is *not* the `driver`. This is what keeps the fetch
client sink quiet and the push server sink active, and it is the reason the
data path is asymmetric.

## Data plane: the daemon-to-daemon protocol

The daemon-to-daemon records ride in the body region of a `ctp_t` envelope over
the TLS channel. The relevant opcodes (`ctp.h`):

- `CT_TRANSFER_READY 5` — the driver source (a fetch) is open and begins to
  pump; the peer's sink treats receipt as a no-op, and the bytes follow via
  `CT_TRANSFER_DATA`.
- `CT_TRANSFER_DATA 6` — file bytes at `{cookie, offset}`, followed in the same
  record by the payload.
- `CT_TRANSFER_EOF 7` — no more bytes for this cookie.
- `CT_TRANSFER_ERROR 8` — a local open/transfer failed.
- `CT_TRANSFER_REQUEST 9` — the sink asks the source for bytes at
  `{cookie, offset, len}` (`len <= CT_CHUNKMAX`).

All 8-byte fields travel in network byte order. `CT_CHUNKMAX` is sized so a
full-chunk `CT_TRANSFER_DATA` record is exactly `CT_TLSMAXPAYLOAD` (16384),
keeping a full chunk inside a single TLS fragment so `gnutls_record_send` will
not split it. `CT_MAX_RECORD` is the largest record the daemon accepts on a
channel.

### Push: sink-driven pull

For a client-to-server transfer the server's driver sink opens the file, sends
the first `CT_TRANSFER_REQUEST`, and then, after each chunk lands
(`ct_transfer_data_arrived`), issues the next `CT_TRANSFER_REQUEST` for
`CT_CHUNKMAX` more bytes. The client's earlier source answers each
`CT_TRANSFER_REQUEST` (`ct_transfer_request_arrived`): it `pread()`s up to the
requested length at the requested offset and replies with a
`CT_TRANSFER_DATA`. When the bytes served reach the source's registered length
it sends the definitive `CT_TRANSFER_EOF` and reports `CT_FILEDONE` locally so
its own finalize returns. A REQUEST that no longer has a live source record —
or that targets a *driver* (pump-driven) fetch source — is dropped.

### Fetch: source-driven pump

For a server-to-client transfer the server's driver source runs a pump
(`ct_pump_do_start`). The pump works one chunk at a time, entirely on the event
loop: it `pread()`s a chunk from the source file and fires it at the channel
with a completion hook; when that chunk's bytes hit TCP, the send worker
re-arms the pump and it reads the next chunk. The client's earlier sink stays
passive, writing each `CT_TRANSFER_DATA` into its file (or spool). The pump
emits `CT_TRANSFER_EOF` once the file is exhausted and finishes.

### Backpressure: one chunk in flight

In both directions exactly one chunk (`CT_CHUNKMAX`) is ever in flight. The
next chunk is only read after the previous one has landed on TCP, and that is
the transfer's backpressure. This also means nothing in the pump ever blocks
the loop: a `libuv` blocking wait would deadlock the daemon, because a
`gnutls` send only returns once the loop has done the TCP write, and the loop
cannot do the TCP write while it is inside that wait.

## Terminal states and error handling

- A daemon pushes a terminal status to its local app over the vside as
  `CT_FILEDONE` (`cookie`, `nbytes`, `status`). The status is in the SFTP
  error space (`CT_STATUS_*`, 0 == success); the app's SE layer maps it back
  to `SE_SUCCESS` / `SE_FAILURE` at finalize. `ct_errno_to_status` maps local
  `errno` into these; `CT_STATUS_TIMEOUT` means channel death or
  cancellation.
- Completion is **EOF-driven**: the transfer is over when the source sends
  `CT_TRANSFER_EOF`, never inferred from a short chunk. A sink that sees
  `CT_TRANSFER_EOF` (or `CT_TRANSFER_ERROR`) finalizes its record, and if the
  byte count written does not match the registered length it downgrades the
  status to `CT_STATUS_IOERR`.
- A peer-originated `CT_TRANSFER_ERROR` is the *legitimate* terminal state
  (the source's pump failed), so the channel stays up for other traffic. By
  contrast a *torn stream* — an unknown record, an offset gap/overlap, or a
  `pwrite` failure on the sink — sends `CT_TRANSFER_ERROR` to the peer, closes
  the transfer with the local app, and destroys the channel.
- **Channel death.** When a tunnel channel tears down, every pending transfer
  that rode it can never complete (no REQUEST/DATA/EOF will ever arrive).
  `free_dest` calls `ct_fail_dest_transfers`, which walks the whole cookie
  table via `ct_cookie_foreach` and fails every record whose peer matches the
  dead destination with `CT_STATUS_TIMEOUT` (a terminal `CT_FILEDONE` before
  the record is freed). This is what closes both hangs: a server-side sink
  waiting on a dead client, and a client-side source waiting on a dead server.
  The walk is idempotent, and `ct_rec_free_now` is a no-op while a pump still
  holds a `refs` reference to the record.

## Bandwidth estimation

RPC2's normal estimator derives bandwidth from the roundtrip time of the RPCs
that carry it. Those messages are tiny, so they mostly measure latency and
give a weak bandwidth signal. Classic SFTP helped by updating the estimate
from each acknowledged window; TCPFTP moved the bytes out of the SFTP loop, so
the completed daemon transfer is now the observation.

`tcpftp_register_local` records a start timestamp (`FT_Interval_Start`), and
`tcpftp_finalize` stops it as soon as the daemon's terminal `CT_FILEDONE`
arrives — before any in-VM spool readback, which is local disk work. On a
successful transfer with a nonzero byte count, `tcpftp_finalize` calls
`RPC2_UpdateBW` with the elapsed time and the transferred bytes. Since both
the client and the server call `tcpftp_finalize`, each end feeds its own view
of the link into its host estimate. The bytes are attributed to the direction
that actually carried the file (`BWlo_out`/`BWhi_out` for a source,
`BWlo_in`/`BWhi_in` for a sink); the opposite direction only saw protocol
overhead and is left alone. Unlike `RPC2_UpdateEstimates`, this path does not
touch the RTT estimate: a file transfer duration says nothing about the
network roundtrip time.

The observation is also appended to the host's `SE_MEASUREMENT` log, so it
shows up through `RPC2_GetNetInfo` like the old `sftp_UpdateBW` entries.
Piggybacked files never involve the daemon and therefore do not produce this
measurement; the existing RPC roundtrip already carries their bytes.

## Side effect wiring

The production path is the SFTP side effect with the offload turned on;
`tcpftp.h` also defines a standalone `TCPFTP` SE (`TCPFTP_Activate`) and the
shared file-registration helpers. Both share the same per-connection state,
`struct TcpFtpState` (cookie, got-block, and the in-VM sink spool fd, plus the
timestamp of an in-flight transfer), embedded in the standalone entry and in
the SFTP `SFTP_Entry`.

On the SFTP path (`sftp1.c`), once a connection is `TcpFtp`:

- `SFTP_MakeRPC1` (client) first tries a *push piggyback* (second and later
  calls only: the file may ride the request and skip the daemon), and on a
  fetch opens the sink file best-effort so a piggybacked reply can be written.
  Otherwise it resolves the local file, registers it with the daemon
  (`tcpftp_register_local`, in role source/sink from `TransmissionDirection`),
  packs the cookie and appends it, sets `SFTP_TCPFTP`, and still piggybacks the
  SFTP parms on the first call. If the codatunnel is unusable it *falls back
  to the in-VM SFTP path* rather than retrying.
- `SFTP_GetRequest` (server) peels the 8-byte cookie off the tail of the body
  after the parms, records `GotBlock`.
- `SFTP_InitSE` (server) skips the in-VM pump entirely (`GotBlock` is set) —
  there is no in-process file loop; the daemon does the work.
- `SFTP_CheckSE` (server) first tries a *fetch piggyback* (the file may ride
  the reply and skip the daemon entirely); on a miss it registers the local
  file with the client's cookie, finalizes (`tcpftp_finalize` waits for the
  daemon's terminal status and, for an in-VM sink, drains the spool back into
  the buffer), and frees the SFTP IO.
- `SFTP_MakeRPC2` (client) first peels a piggybacked reply off the body and
  writes it to the sink, releasing the daemon registration non-blocking (no
  `tcpftp_finalize` — it would deadlock the io thread that demuxes
  `CT_FILEDONE`); otherwise it finalizes as before. `sftp_FreeSEntry` releases
  any in-flight cookie and spool fd so an aborted transfer cannot leak the
  daemon slot.

The standalone `TCPFTP` SE (`tcpftp1.c`) performs the same register → wait →
finalize dance through its own `MakeRPC1`/`MakeRPC2`/`GetRequest`/`CheckSE`
entry points and the same `tcpftp_register_local` / `tcpftp_finalize`
helpers, with the shared `TcpFtpState` in the `TCPFTP_Entry`, plus the
piggyback paths above: push in `MakeRPC1`, fetch squirrel in `CheckSE` with
the append in `SendResponse`, receipt in `MakeRPC2`, and — on the server — the
push-piggy region peeled in `GetRequest` and written in `CheckSE`.

## References

- [SFTP Internals](sftp_internals.md) — the in-process file loop that TCPFTP
  replaces.
- [Adding New Kinds of Side Effects](se_internals.md) — the `SE_*` entry-point
  template the TCPFTP and SFTP side effects implement.
- `ctp.h` — the daemon wire protocol (opcodes, `ct_filereg`, chunk sizing).
- `cookie.h` / `cookie.c` — the cookie table shared by both daemons and the
  app, and its `ct_cookie_foreach` teardown walk.
- `tcpftp.h` — the per-connection state, registration/finalize helpers, and the
  cookie param-block (de)serialization.
- `sftp.h` / `sftp1.c` / `sftp3.c` — the shared piggyback machinery: the
  `sftp_vfile_*` primitives, `sftp_vfile_piggy`, `sftp_AddPiggy`, and the
  `SFTP_PIGGY` / `SFTP_TCPFTP` flag contract.
