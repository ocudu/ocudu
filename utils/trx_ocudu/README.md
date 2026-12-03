# Amarisoft support

Amarisoft's UE can be interfaced with `ocudu` applications using a custom TRX driver implementation without the need of
any RF device.

In order to enable the TRX driver compilation, the TRX driver header path must be provided:

```bash
cmake .. -DENABLE_EXPORT=TRUE -DENABLE_ZEROMQ=TRUE -DENABLE_TRX_DRIVER=TRUE -DTRX_DRIVER_DIR=<path to trx_uhd-linux-...>
make trx_ocudu_test
ctest -R trx_ocudu_test
```

Make sure CMake finds the file `trx_driver.h` in the specified folder. CMake must print a similar line:

```txt
-- Found trx_driver.h in TRX_DRIVER_DIR=/home/user/amarisoft/2021-03-15/trx_uhd-linux-2021-03-15/trx_driver.h
```

A symbolic link must be done for the UE application to load the driver:

```bash
cd <path to lteue-linux-...>
ln -s <path to ocudu build directory>/utils/trx_ocudu/libtrx_ocudu.so trx_ocudu.so
```

And finally, the UE's RF configuration shall be:

```cfg
  rf_driver: {
    // Select ocudu TRX driver.
    name: "ocudu",

    // TCP transmit and receive ports.
    tx_port0:  "tcp://*:6000",
    rx_port0:  "tcp://localhost:5000",
    tx_port1:  "tcp://*:6001",
    rx_port1:  "tcp://localhost:5001",
    tx_port2:  "tcp://*:6002",
    rx_port2:  "tcp://localhost:5002",
    tx_port3:  "tcp://*:6003",
    rx_port3:  "tcp://localhost:5003",

    // ocudu logging level.
    log_level: "info",

    // Enables a noise generator in the uplink path. Determines the noise power spectral density in dBm/Hz for each gNb
    // receive channel.
    noise_spd: -174,
  },
```

## Socket connections

The optional `tx_connection` and `rx_connection` parameters select whether the transmit and the receive sockets bind
their addresses or connect to the peer. Each applies to every port of the side that sets it:

| Parameter       | Values            | Default   |
| --------------- | ----------------- | --------- |
| `tx_connection` | `bind`, `connect` | `bind`    |
| `rx_connection` | `bind`, `connect` | `connect` |

The gNB takes the same keys in `ru_sdr.device_args` and the UE in `rf_driver`. Each port needs one side that binds and
one side that connects, so the transmit socket of one side and the receive socket of the other must take opposite
values. A port that both sides bind or both sides connect never carries samples, and no error is printed. The examples
use one port on each side.

The gNB and the UE each bind one port and connect to the other. This is the default, and the configuration above:

```yaml
ru_sdr:
  device_driver: zmq
  device_args: tx_port=tcp://127.0.0.1:5000,rx_port=tcp://127.0.0.1:6000
```

```cfg
  rf_driver: {
    name: "ocudu",
    tx_port0: "tcp://*:6000",
    rx_port0: "tcp://localhost:5000",
  },
```

The gNB binds both ports and the UE opens both connections, for example when only the UE can reach the gNB:

```yaml
ru_sdr:
  device_driver: zmq
  device_args: tx_port=tcp://*:5000,rx_port=tcp://*:6000,rx_connection=bind
```

```cfg
  rf_driver: {
    name: "ocudu",
    tx_port0: "tcp://<gNB address>:6000",
    rx_port0: "tcp://<gNB address>:5000",
    tx_connection: "connect",
  },
```

The UE binds both ports and the gNB opens both connections:

```yaml
ru_sdr:
  device_driver: zmq
  device_args: tx_port=tcp://<UE address>:5000,rx_port=tcp://<UE address>:6000,tx_connection=connect
```

```cfg
  rf_driver: {
    name: "ocudu",
    tx_port0: "tcp://*:6000",
    rx_port0: "tcp://*:5000",
    rx_connection: "bind",
  },
```

An invalid or repeated `tx_connection` or `rx_connection` stops the gNB at configuration validation and makes the UE
fail to start its session. The gNB also checks each port address at configuration validation. It accepts `tcp://` with a
host and a port from 1 to 65535, and `ipc://` with a path. The wildcard host of `tcp://*:5000` and the wildcard path of
`ipc://*` are only accepted on a socket that binds.
