# Network channels

Two computers in the car: the **dash**, which has the CAN bus and the driver's display, and the
**streamer**, which composites the live-stream overlay and has neither. The streamer needs the
same channels the dash has. This is how they get there.

```
CAN ──► dash (raydash) ──UDP broadcast──► streamer (raydash) ──► overlay ──► encoder
                │                                    │
             display                            no CAN, no display
```

The dash adds a top-level `broadcast` section; the streamer adds a `providers.net` section. Every
channel the dash has — CAN, gpsd, lm-sensors, lap timers, accumulators — appears on the streamer
under the same name, with the same units and digits, and the streamer's config lays them out,
logs them, and alarms on them exactly as if they were local.

## Configuration

On the dash:

```json
"broadcast": {
  "interface": "eth0",
  "port": 7373,
  "rate": 30
}
```

`interface` may be omitted when the machine has exactly one up, broadcast-capable IPv4 interface;
with more than one it is required, and the dash refuses the config rather than guessing which
network the telemetry should go out on (the error names the candidates). `rate` is the data frame
rate in Hz, `metadataRate` defaults to 2 Hz, and `maxPayload` defaults to 1400 bytes.

**A named interface does not have to exist yet.** `dash.service` runs `After=basic.target` —
deliberately, so the driver's display comes up without waiting on DHCP — which means raydash
routinely starts before `eth0` does. A publisher that insisted on its interface at construction
would throw, `applyConfig()` would fall back or fail, and the whole config would go down (no
gauges, no logging) over a cable that came up a second later. So a named interface is resolved on
the publish thread instead, and retried until it appears:

```
broadcast: eth0 is not up; waiting for it
broadcast: publishing 143 channels (epoch db5465228f658e24) to 10.0.255.255:7373 on eth0 at 30 Hz
```

The same loop re-resolves every two seconds thereafter, so the publisher also survives the
interface going down and coming back, and follows it to a new broadcast address if DHCP hands out
a different lease. Ticks with nowhere to send are skipped, not queued — a stream of current values
has nothing worth buffering.

Auto-selection (no `interface`) is the one case that still fails at config load, because "which of
these two interfaces did you mean" is not a question that waiting can answer. Once it has picked
one, that name is pinned and treated exactly as though it had been configured, so it recovers from
the interface disappearing the same way.

On the streamer:

```json
"providers": {
  "net": { "port": 7373 }
}
```

`timeoutMs` (default 500) is the received channels' own timeout, and `discoveryTimeoutMs`
(default 2000) is how long startup waits for the dash's metadata before coming up empty.

Nothing else about either config changes. The streamer's `pages`, `overlay`, `log`, `annunciator`
and `lap_timer` sections all reference channel names as usual.

## Why broadcast, and why UDP

The car's network is a handful of nodes on a wire — dash, streamer, encoder, modem — so the cost
of a broadcast reaching all of them is irrelevant, and it buys three things a connection wouldn't:

- **The publisher has no state to manage.** No connect, no reconnect, no retry, no knowing who is
  out there. It sends whether or not anyone is listening, and starts helping a receiver the
  instant one appears.
- **A stalled receiver cannot drag the dash down.** Over TCP, a streamer box that hiccups leaves
  the sender's socket buffer absorbing frames, and the overlay silently falls seconds behind
  reality without the connection ever dropping. There is no back-pressure to inherit here.
- **Any number of receivers, for free.** A laptop in the paddock, a spare logger, a `socat` for
  debugging — all just bind the port.

Losing a datagram costs one sample and nothing else, because every data frame carries the current
value of every channel rather than a delta. The next frame, 33 ms later, heals it. That is the
right trade for telemetry, which is latest-value-wins state and not a message log.

The publisher sends to the **selected interface's** broadcast address (e.g. `192.168.1.255`)
rather than `255.255.255.255`, so the datagram leaves the interface that was chosen without
needing `SO_BINDTODEVICE` and the privileges that wants. An interface only has to be `IFF_UP`, not
`IFF_RUNNING` — a dash whose streamer box isn't plugged in yet still selects the right interface
and sends into a cable nobody is on.

## Wire format

MessagePack, one datagram per frame, encoded and decoded by `src/net/protocol.{h,cpp}` — which is
pure, knows nothing about sockets, and is unit-tested on its own.

Two frame types share the port. Every frame carries:

| Key | Type | Meaning |
|-----|------|---------|
| `v` | uint | Protocol version (currently 1). A frame of any other version is dropped. |
| `t` | str | `"m"` metadata, `"d"` data |
| `b` | uint64 | Boot id — random per publisher instance |
| `e` | uint64 | Epoch — a hash of the whole channel list |
| `i` | uint | Index of the first item in this slice |

**Metadata** (`t: "m"`), sent at `metadataRate`:

| Key | Type | Meaning |
|-----|------|---------|
| `count` | uint | Total channels, across all slices |
| `channels` | array | `{ "name", "unit", "digits" }`, in channel order |

**Data** (`t: "d"`), sent at `rate`:

| Key | Type | Meaning |
|-----|------|---------|
| `s` | uint64 | Sequence number; all slices of one sample share it |
| `us` | uint64 | Microseconds since the publisher started |
| `val` | array | One entry per channel: a float64, or **null** for "no reading" |

Data frames identify channels **positionally**: `val[i]` is the channel at index `i` of the
metadata list. That is what keeps them small — a hundred channels is about 900 bytes — and the
epoch is what makes it safe.

A `null` value is a channel the publisher currently has no reading for (timed out, never seen).
Sending that explicitly, rather than omitting the channel, lets the receiver clear its own channel
within one frame instead of waiting out a local timeout, so staleness on the streamer matches
staleness on the dash. This is what makes `std::optional<double>` survive the wire intact.

Metadata is spelled out in readable keys and data is terse, on the grounds that you will read a
metadata frame in a packet dump and you will not read ten thousand data frames.

### Slicing

Neither frame type is allowed to exceed `maxPayload` (1400 bytes by default, comfortably under a
1500-byte MTU). Anything longer is split across datagrams carrying successive `i` values, because
relying on IP fragmentation would mean one lost fragment discards the whole sample. Slices are
applied independently: losing one slice of a data frame stales that range of channels for a frame
and leaves the rest current.

The encoder measures the encoded size rather than predicting it, and shrinks the slice until it
fits — channel names can be any length. A single channel too large to fit alone is emitted
oversized rather than dropped or looped over.

## The epoch, and why a rebuild

The epoch is an FNV-1a hash of every channel's name, unit and digits, in order. Two publishers
with identical channel lists produce the same epoch; any add, remove, rename, reorder or change of
units produces a different one.

It exists because the data frames' indices are only meaningful against a particular channel list.
A receiver applies a data frame only if its epoch matches the metadata the receiver was built
from; a frame from a dash that has since been reconfigured is dropped rather than written into the
wrong channels.

**The receiver's channel list is fixed at construction.** This is a deliberate constraint, not a
limitation of the implementation: gauges hold raw `Channel*` (see "Key Ownership Patterns" in
CLAUDE.md), and `Logger` snapshots the channel list to write its CSV header. A channel that
appeared later would be invisible to both.

So when a complete metadata set arrives with an epoch other than the one the provider was built
from, `NetworkChannelProvider::epochChanged()` goes true and `main.cpp` rebuilds the whole
`DashState` from the current config — the same path a config file change takes, with the same
fallback behaviour. The old provider is destroyed and a new one is constructed against the new
channel list. Rebuilds are rate-limited to one per five seconds, so two publishers disagreeing on
one port can't rebuild the dash every frame.

The same mechanism covers boot order. A streamer that comes up before the dash finishes
`discoveryTimeoutMs`, builds nothing, and rebuilds when the dash appears; there is no
retry-until-ready loop anywhere.

A rebuild costs what a config reload costs, including lap-timer state (see ROADMAP item 4).

### Publisher restarts

A publisher restarting resets its sequence numbers, which would otherwise look exactly like a
flood of reordered datagrams and be discarded. The random per-instance boot id `b` is what
distinguishes "this publisher restarted" from "these datagrams arrived out of order": a change of
boot id resets sequence tracking, while a lower sequence number under the same boot id is a
genuinely stale datagram and is dropped.

## Operational notes

- **One publisher per port.** A receiver applies whatever metadata it sees; two dashes publishing
  different channel lists to one port will fight, and the rebuild rate limit is what keeps that
  merely useless rather than catastrophic. Give a second publisher its own port.
- **No authentication, no encryption.** This is a private wire in a car. Don't bridge the port to
  a network you don't control, and be aware that a modem on the same subnet sees the broadcasts.
- **Boot order doesn't matter.** Dash before streamer, streamer before dash, either before the
  network: every combination converges. The publisher waits for its interface, and the receiver
  rebuilds when metadata finally arrives.
- **Bandwidth.** 100 channels at 30 Hz is roughly 30 kB/s, plus about 6 kB/s of metadata. On
  100 Mbit ethernet that is noise.
- **Latency.** One hop on a local wire, under a millisecond, against a ~33 ms frame period —
  irrelevant next to the video pipeline it feeds.
- **Debugging.** `tcpdump -i eth0 -X udp port 7373` shows the traffic; metadata frames are
  readable in the hex dump because their keys are spelled out.

## Code layout

| File | Role |
|------|------|
| `src/net/protocol.{h,cpp}` | Encode/decode, epoch, slicing. Pure — no sockets, no threads. |
| `src/net/interfaces.{h,cpp}` | Enumerating and selecting a broadcast interface. |
| `src/net/channel_publisher.{h,cpp}` | Transmit side: snapshots a `ChannelProvider`, sends on a thread. |
| `src/net/network_channel_provider.{h,cpp}` | Receive side: a `ChannelProviderBase` fed by a receive thread. |
| `test/net_protocol_test.cpp` | Codec round-trips, epoch behaviour, slicing, junk rejection. |
| `test/net_channels_test.cpp` | Publisher and provider end to end over loopback. |

Three `PublisherOptions` fields exist for tests and are not exposed in `config.json`:
`destinationOverride` sends to one address instead of the interface broadcast (which is also what
a future unicast mode would want), `interfaceLookup` replaces `getifaddrs()` so a test can bring
an interface up, move it and take it away, and `resolveInterval` shortens the retry period so
those tests don't wait out the real two seconds.

## Possible extensions

- **`rayreplay` as a publisher** — feeding the streamer from a recorded CSV would let the whole
  overlay be developed with no car involved.
- **Unicast to a configured host** — `destinationOverride` is already the mechanism; it would only
  need a config key and a name.
