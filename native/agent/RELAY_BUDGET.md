# Native desktop budget relay integration

The initial SessionReady grant is bound to a newly accepted relay attempt.
See the server/internal/relaybudget documentation for policy and operator controls.

## Signaling

- Hello advertises supports_relay_budget (8) and relay_required (9) when the
  Cloudflare TURN destination resolves through a configured proxy.
- ConnectRequest carries prefer_relay (7). Proxy controllers set it immediately.
  A direct controller with can_request_relay (11) retries a failed/timed-out ICE
  negotiation once, using a fresh UUID and prefer_relay=true. The old session is
  ended and its worker/transcript/secrets discarded. Password choice, remembered
  password intent, target/code and video preferences survive. Once proof starts,
  the channel has connected: authentication failures do not trigger relay retry.
  Retry waits 1.1 seconds to allow host cleanup and the incoming debounce.
- Only SessionReady.relay_grant (13) can establish a budget route. An initial
  grant can also arrive on a controller's direct request when the target is
  proxied. Both sides force relay before starting workers. A missing initial
  grant under proxy/prefer_relay fails closed. Direct production sessions receive
  STUN only. A later tag-16 GRANTED cannot convert a direct desktop.
- Initial RelayUpdate sequence must be 1; subsequent grants must increase. The
  controller sends tag-12 RENEW (action 2) after 20 seconds, using grant_id and
  increasing sequence, with at most one outstanding renewal. No ACQUIRE is sent.
  Empty renewal ICE keeps credentials. Signaling reconnect never resets a lease.
- Valid grants require max_total_video_bps=5000000 and valid_for_ms in 1..60000.
  Expiry is the earlier of the absolute wall deadline and the local continuous
  deadline. macOS uses mach_continuous_time, Windows uses GetTickCount64, Linux
  uses CLOCK_BOOTTIME. Sleep and signaling disconnection cannot extend the lease.
- STOP (including the current GRANTED sequence), matching DENIED, expiry and
  SessionEnded reason 8 close budget desktops. Budget shutdown immediately kills
  the worker before normal cleanup; it does not wait for the graceful IPC drain.
  Both peers independently enforce this. Delayed updates cannot revive it.

## Worker contract

Initial JSON contains relay=true, budgetRelay=true, restartIce=true (including
mobile peers; the init flag is exactly budgetRelay),
maxTotalVideoBps=5000000 and ice=[{url,username,credential}, ...]. ICE comes from
the embedded initial grant (RelayUpdate field 7), not the direct SessionReady ICE.
When proxied, only turns: entries are supplied, along with the existing proxy
object resolved for that TURN host. No production lab CA is attached.

Desktop-to-desktop sessions alone negotiate the authenticated proof extension:
the controller sets VideoProfile.restartIce only for a desktop peer when supported;
the desktop host echoes it only when offered and supported; only a negotiated
extension exports the existing desktop signaling path key. Budget authorization
removes the continuity-proof prerequisite, not the desktop-peer prerequisite.

Mobile budget sessions never offer/require/echo VideoProfile.restartIce and never
export or require the desktop path key. Kotlin's proof can omit restart tag 8 in
both directions. Init still has restartIce=true, and the agent's final proof
reply also has restartIce=true so agent_proof.hpp does not clear the worker flag.
This is a LOCAL worker capability flag, not a signed peer capability or echo.
The media workers own authenticated in-band mobile restart/SDP negotiation.
They must not emit mobile rotation ice-description through the desktop Agent path.
A mobile transport-back with an actual relay path is accepted without a desktop
path key; budget expiry and relay-only validation remain mandatory. Existing peer
pulse negotiation is unchanged: the native controller currently calls
clientHello(false, ...) for a mobile target. Media workers must therefore not
assume pulse support merely from budgetRelay/restartIce; their mobile in-band
rotation must work with the pulse capability actually negotiated by that peer.

Workers must enforce relay and the combined 5 Mb/s video ceiling, report the
actual relay path, suppress relay clipboard images/files, and preserve these
restrictions across restarts.

When an increasing renewal supplies new ICE (normally after about four minutes),
the agent queues {"op":"relay-update","ice":[{url,username,credential}, ...]}.
The array has the same shape/filter as init. The worker owns replacement of ICE,
TLS bridge rotation, ICE restart and actual path confirmation. Desktop Agent forwarding of ice-description and restart-ice uses the
existing path key; mobile rotation stays in-band within the workers. Empty ICE renewals produce no worker operation. A deferred host gets the
latest ICE in its init instead. Superseded queued credentials are wiped. Worker
init, rotation queues, signal packets and proxy/TURN JSON are wiped on disposal.

Production file sessions request/accept route=1 only, never fall back, and refuse
sending, receiving or resuming while proxied. AD_TEST_ORIGIN lab route fixtures
remain available. Main.qml displays relay pending/active, denied, STOP and expiry,
and direct-only file refusal.

## Files and targeted checks

- desktop.cpp/.hpp: retry, initial grant, renewal/rotation, stop, deadlines.
- relay_budget.hpp: strict grant parser, lease sequence/deadline policy, clocks,
  separate desktop-proof and worker restart policies.
- main.cpp: Hello flags, safe disposal of inbound signal frames, late tag 16.
- session_signal.hpp: shared ICE parser accepts a selectable repeated field tag.
- proxy_json.hpp: recursive worker JSON wiping and scope guard.
- child.cpp: frame IPC without freeing an unwiped JSON buffer on reallocation.
- files.cpp: production direct-only policy and no proxy bypass.
- ../ui/qt/Main.qml: status/refusal text.
- ../tests/relay_budget_test.cpp: mobile account/password proofs without restart
  offers/echoes, independent worker flags, lease/replay/STOP/sleep/filter/wipe tests.
- Existing ../tests/ice_restart_test.cpp was also run unchanged: CPace path
  export and encrypted rotation negotiation require no continuity proof.

Use the external workspace's deps/prefix/include and libsodium.a to compile the
standalone test. Production and AD_TEST_ORIGIN syntax checks can compile the three
agent .cpp files with -fsyntax-only; no full native build script is required.
Real peer ICE/proxy, Windows runtime, long-session rotation and media stop tests
still belong to the external integration build.

Continuity proof is optional for budget relays and independent of restart support.
Rotation on a live signaling socket never needs one. On signaling disconnection,
a proofless budget desktop closes immediately; it never claims or resumes that
grant. If the server supplies continuity proof for capable desktop peers, the
existing claims/revalidation path retains an active verified worker under the
original budget deadline, sequence and grant ID. Revalidation discards the old
socket's outstanding-renewal marker and requests a fresh higher sequence; it
never replays the lost renewal or extends the local deadline. The deadline check remains
active while disconnected and during asynchronous reconnect authentication.
Expired grants are never revived. No server continuity change is needed just to
rotate relay credentials.
