# rockblock960x

Official Python library for the RockBLOCK 9602, 9603 and 9604 Iridium SBD modems, maintained by [Ground Control](https://www.groundcontrol.com).

```sh
pip install rockblock960x
```

Python 3.10 or later, on Linux, macOS and Windows. For a RockBLOCK 9704, use [rockblock9704](https://pypi.org/project/rockblock9704/) instead.

## Send and receive

```python
from rockblock960x import RockBlock960x

with RockBlock960x() as rb:
    # 115200 baud for a 9604; use 19200 for a 9602/9603.
    rb.begin("/dev/ttyUSB0", baud=115200)

    if rb.session_ready():
        rb.write_mo_buffer("Hello World!")
        result = rb.initiate_session()
        print("Sent" if result.sent else f"Not sent: {result.mo_status_text}")

        # Every session also checks for a message to the modem.
        if result.mt_status == 1:
            print("Received:", rb.read_mt_buffer())
    else:
        print("Not enough signal to send")
```

On Windows the port is a name such as `COM3`; on macOS it is `/dev/cu.usbserial-*`.

**Every session can cost credits**, including one that only checks for messages. The library never starts one by itself.

A 9604 must be in SBD mode to send this way. If `rb.rat_mode` isn't `RatMode.SBD`, call `rb.switch_rat(RatMode.SBD)` first.

## Get a GNSS position

9604 only. This doesn't use credits.

```python
rb.gnss_power_on()
fix = rb.gnss_wait_for_fix()
if fix.valid:
    print(fix.latitude, fix.longitude, fix.altitude_m, fix.time)
rb.gnss_power_off()
```

## More

- [Guide and more snippets](https://github.com/rock7/RockBLOCK-960x#readme)
- [Python examples](https://github.com/rock7/RockBLOCK-960x/tree/master/python/examples), including sending without blocking
- Hardware documentation: [RockBLOCK 9604](https://docs.groundcontrol.com/iot/rockblock-9604), [RockBLOCK 9602/9603](https://docs.groundcontrol.com/iot/rockblock)
