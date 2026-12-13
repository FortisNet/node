# FortisWire private link lab

Use this lab to test connecting and disconnecting from Flutter with real certificate checks and encrypted TCP and UDP. Two Linux network namespaces run on **one Docker host**. The desktop controls the test client. Its traffic never enters this tunnel.

## Run

Start in the Node checkout. Use a disposable Docker engine with Linux TUN and the cached lab builder from the [VPN lab](../README.md). The host needs Python 3.10+, OpenSSL, tar and Docker. For the last two commands, keep the Flutter checkout at `../app-vpn`, with desktop tooling and packages installed. On macOS open the normal preview once to create its sandbox if needed.

```sh
sh vpn/point/linux-test.sh
FW_FLUTTER_TEST=1 sh vpn/point/linux-test.sh
FW_FLUTTER_TEST=run sh vpn/point/linux-test.sh
```

Choose **Connect to peer** and wait for **Private route active**. Disconnect or quit to release it. The interactive lab containers expire after 30 minutes and each association lasts up to four minutes. Start the command again for a new lab. With no binary argument the script compiles against the builder's OpenSSL. To test the pinned package, append the path to its Linux `fortis-link` executable. Use [the package checks](../../docs/deployment/fortiswire.md) to validate its manifest first.

The automated checks verify the selected route, a private DNS A response for `fortis.test`, a random 256 KiB TCP echo, explicit disconnect, loss of the controller, reconnect and peer termination. They check that the transient TUN disappears and the client resolver file is unchanged. The DNS responder supplies one synthetic record with zero TTL. There is no recursive resolver, public egress or host DNS configuration.

## Trust and lifecycle

* [linux-test.sh](linux-test.sh) creates an internal bridge with no published ports. Each container gets a temporary role key, certificates and binary in tmpfs. The controller has namespace network administration and DNS bind privileges. The worker drops Linux capabilities and sets no-new-privileges. No container receives the Docker socket.
* [agent.py](agent.py) fixes the role, credentials, bind and peer IPv4 endpoints before accepting commands. The client listens in an owner-only directory. Anyone controlling that account or the Docker daemon is trusted. The [test relay](relay.py) proxies lifecycle bytes via Docker exec. Neither keys nor IP traffic cross this channel.
* Send ASCII C on a fresh Unix stream. After both pins, reciprocal approval and the encrypted DNS exchange, the agent sends T for a Linux TUN or D for the socket diagnostic. Send X to disconnect. The agent replies X after the worker exits. EOF also requests cleanup. Unexpected replies or EOF clear the UI's active state. The offline preview key policy has no authority here.
* Each worker inherits a nonblocking packet descriptor. The last descriptor closes with the worker. Exclusive, nonpersistent TUN creation prevents reuse of an existing interface. The Linux agent sets only the peer route. See the [control records and timing](../../docs/FortisWire.md#private-point-profile).

## Portable diagnostic

On macOS with the existing Node OpenSSL 3.5.10 build, run these from the Node checkout.

```sh
sh vpn/point/build-mac.sh
FORTIS_LINK="$PWD/vpn/build/fortis-link" python3 -B vpn/point/test_agent.py
```

This uses a datagram socket pair in place of TUN. Tests cover malformed local commands, reconnect and rejection of a different certificate with the same approved name. It grants no route. All credentials here are disposable lab fixtures. Keep the controllers out of release images.
