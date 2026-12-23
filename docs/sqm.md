# Keep the connection responsive under load

If calls and games stutter while somebody uploads or downloads, SQM can help. It holds back a little of the speed so that no queue builds up
in the modem. It is built in and off.

On this router two things differ from most SQM guides. Without them it does nothing.

## 1. Turn the fast path off

The router passes known connections through a fast path that SQM cannot see.

In LuCI, open Network > Firewall. Under Routing/NAT Offloading, set Flow offloading type to **None**, then Save & Apply.

## 2. Choose the right port

Open Network > SQM QoS. The page starts with a port that does not exist here, `eth1`:

![SQM page as it is at first: interface eth1, 85000 and 10000 kbit/s](images/sqm.png)

1. **Interface name**: choose `wan`. If your provider needs a login (PPPoE), choose `pppoe-wan`.
2. **Download and upload speed**: about 90 % of what you measure without SQM. The unit is kbit/s, so 400 Mbit/s at 90 % is `360000`.
   `0` leaves a direction alone.
3. Tick **Enable this SQM instance**, then Save & Apply.

## Is it worth it?

- Often the upload alone is enough. The author of the base port measured this on their router: a full upload raised the ping from 15 ms to
  5 seconds, and with SQM it stayed at 15 to 16 ms, for about 12 % less upload speed.
- SQM costs a lot of CPU time, and the fast path is off. A line near 1 Gbit/s will get slower. How much this router manages with SQM has not
  been measured.
- If the ping stays low under load anyway, leave SQM off.

To go back, untick it and set Flow offloading type to **Software flow offloading** again.
