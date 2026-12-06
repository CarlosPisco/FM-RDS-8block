# RDS de 8 bloques: datacasting de archivos sobre FM con GNU Radio

Código anexo a la tesis **"Desarrollo de un sistema para la transmisión de datos mediante datacasting usando la señal de radio FM"** (PUCP, Grupo de Telecomunicaciones Rurales).

Versión modificada del módulo [gr-rds](https://github.com/bastibl/gr-rds) de Bastian Bloessl que extiende el grupo RDS de 4 a **8 bloques** para transmitir **archivos** sobre FM, junto con los scripts que automatizan el envío y la recepción.

## Contenido

```
.
├── gr-rds-modificada/   # Módulo OOT de GNU Radio (encoder, decoder y parser modificados en lib/)
│   └── diagrams/        # Flowgraphs (.grc) de TX y RX: BPSK, QPSK y 8-PSK
└── automatización/
    ├── tx_manager_sync.sh   # Gestor del TX: cola de archivos y espera de ACK
    ├── rx_manager.sh        # Gestor del RX: monitoreo de sincronización y reinicios
    └── scriptRx.py          # Estadísticas de bloques correctos/errados (lo invoca el parser)
```

## Cambios respecto a gr-rds

- Grupos de **8 bloques** (8 × 26 bits) en lugar de 4.
- Grupo tipo 12 para archivos: índice de 16 bits y **14 bytes** de datos por grupo.
- Header (`0xFFFF`) con extensión y tamaño del archivo.
- Lote de **10 transmisiones** por archivo; al completarse, el receptor envía un ACK.
- Registro de bloques correctos/incorrectos con marca de tiempo (`bloques_logs.txt`) para evaluar sincronización y BLER.

## Requisitos

- Ubuntu **24.04** y GNU Radio **3.9** con herramientas de compilación (`gnuradio-dev`, `cmake`, `g++`, `libboost-all-dev`)
- Python 3 y PyQt5
- `netcat-traditional` (los scripts usan `nc -u -l -p`): `sudo apt-get install netcat-traditional`
- Hardware: ADALM-PLUTO (TX) y RTL-SDR (RX)

## Instalación del módulo

```bash
cd gr-rds-modificada
mkdir build
cd build
cmake ..
make
sudo make install
sudo ldconfig
```

> Si ya tienes el `gr-rds` original instalado, desinstálalo antes para evitar conflictos.

## Uso

1. Abre el flowgraph deseado de `gr-rds-modificada/diagrams/` y genera el `.py` desde GRC. Los managers esperan los nombres `RDS_8psk_only_tx.py` y `RDS_8PSK_only_rx.py` (u otros si cambias `TX_SCRIPT` / `RX_SCRIPT`).
2. Edita las variables al inicio de los scripts:
   - `tx_manager_sync.sh`: `TX_SCRIPT`, `FILES_TO_SEND`, `RX_NOTIFY_IP` (IP del receptor).
   - `rx_manager.sh`: `RX_SCRIPT`, `TX_IP` (IP del transmisor).
3. Ejecuta desde `automatización/`, con los flowgraphs generados en la misma carpeta (el parser invoca `./scriptRx.py` desde el directorio de trabajo):

```bash
# Receptor (primero)
./rx_manager.sh

# Transmisor
./tx_manager_sync.sh
```

El TX transmite cada archivo hasta recibir el ACK del RX; al terminar el último archivo ambos gestores se cierran.

## Comunicación TX/RX (UDP)

| Puerto | Sentido | Mensaje |
|---|---|---|
| 47000 | RX Manager → TX Manager | ACK de archivo completo |
| 47001 | TX Manager / Parser → RX Manager | `tx_start`, `tx_complete`, `rx_ack_sent` |
| 47002 | Encoder → TX Manager | `tx_in_progress` |
| 47003 | TX Manager → RX Manager | `tx_in_progress` del primer archivo |

## Resultados generados

- `<nombre>_<tamaño>bytes.<ext>`: archivo reconstruido.
- `tiempos_recepcion_<tamaño>bytes.txt`: tiempos de las 10 transmisiones y estadísticas de bloques.
- `bloques_logs.txt`, `rx_manager.log`, `rx_restart_history.log`: registros de bloques, eventos y reinicios del receptor.

## Licencia y créditos

GPL-3.0, igual que el proyecto original; los archivos derivados conservan el copyright de Bastian Bloessl.

Modificaciones y automatización: **Carlos Pisco Tejada**, asesor: **Cesar Cordova Bernuy**.
