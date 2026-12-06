# Wali mainboard/subboard UART protocol v1

Both ESP-IDF projects include the same source header, `wali_uart_protocol.h`,
from this directory. Keep that header alongside both projects when copying or
building them. UART is 115200 baud, 8 data bits, no parity, one stop bit, with
3.3 V logic and crossed TX/RX.

| Offset | Size | Field |
| ---: | ---: | --- |
| 0 | 2 | Magic: `57 4c` (`WL`) |
| 2 | 1 | Version: `01` |
| 3 | 1 | Type |
| 4 | 2 | Sequence, little-endian |
| 6 | 2 | Payload length, little-endian, maximum 16 |
| 8 | N | Payload |
| 8+N | 2 | CRC-16/CCITT-FALSE over magic through payload, little-endian |

Messages:

| Type | Direction | Payload | Meaning |
| ---: | --- | --- | --- |
| 1 | Main -> sub | 4-byte main boot session | Heartbeat, once per second |
| 2 | Sub -> main | 4-byte sub boot session | Heartbeat response with matching sequence |
| 3 | Main -> sub | `image_id(1), transition(1), ttl_ms(2)` | Select an image ID available on the subboard; `ttl_ms=0` holds until changed or reset |
| 4 | Sub -> main | `acked_type(1), status(1), image_id(1)` | ACK for type 3 with matching sequence; status 0 is accepted, 1 is invalid request |

Both boot sessions are random 32-bit values generated at startup. When either
session changes, the receiving board discards duplicate sequence history or
its confirmed display state. The mainboard then sends the current desired eye
again. A repeated `EYE_SET` sequence and payload in one mainboard session
receives an ACK without applying the command twice. The parser rejects unknown versions,
lengths above 16, and bad CRCs. Mainboard retries unacknowledged `EYE_SET`
frames up to three total sends and reports offline after three seconds without
a heartbeat response. ACK confirms that the command entered the subboard's
display queue; the LCD update follows in the display task.

The current mainboard maps XiaoZhi idle/startup to IMAGE_07, listening to
IMAGE_08, connecting to IMAGE_09, and speaking/notification to IMAGE_10.
`Connecting` is the XiaoZhi connection state, not a dedicated thinking state.
A mainboard BOOT long press selects the next built-in numbered image for 15 seconds,
then automatic state mapping resumes. The transition byte is reserved in this
version; valid values 0 or 1 are accepted, with no animation yet.
