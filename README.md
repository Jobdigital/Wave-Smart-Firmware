# Ecovermic (Arduino ESP32)

Firmware local para el dispositivo Ecovermic con sensores DHT11 y HW103,
pantalla LCD 16x2 y configuración Wi-Fi mediante WiFiManager. Conserva el
funcionamiento local existente: lectura de sensores cada 5 segundos, salida por
serie y actualización de la LCD.

## Telemetría al backend

El firmware se conecta por WSS a `wss://ecovermic.localto.net/telemetry/device`
cuando hay Wi-Fi y una clave de telemetría aprovisionada. El identificador del
dispositivo es la MAC de fábrica en 12 hexadecimales mayúsculas, con el mismo
formato que `ESP.getEfuseMac()` en Arduino y que usa el backend.

La conexión sigue el protocolo de desarrollo del backend:

1. Sincroniza la hora por SNTP y valida el certificado TLS del servidor.
2. Recibe el `challenge` del servidor y responde `auth` con el HMAC-SHA256 de
   `telemetry-v1:<ID>:<nonce>` usando la clave individual del equipo.
3. Tras recibir `authenticated`, envía lecturas JSON con `temperature`,
   `humidity`, `soilAdc` y `soilMoisture`. No hay sensor de pH, por lo que el
   campo opcional `ph` se omite y el backend lo guarda como nulo.

Para no llenar la base de datos, solo envía una lectura cuando ocurre una
variación importante respecto a la última lectura enviada:

- Temperatura ambiente: al menos 0.5 °C.
- Humedad ambiente: al menos 2.0 %.
- Humedad de suelo estimada: al menos 3 %.
- Cambio de validez de los sensores (los valores no disponibles se envían como
  `null`).
- Primera lectura tras autenticarse o reconectarse.
- Solicitud explícita `{"type":"request"}` enviada por el backend: el firmware
  fuerza el envío de la siguiente lectura del sensor aunque no haya variación,
  para que el frontend reciba datos actuales al conectarse.

También respeta el límite del backend de como máximo una lectura por segundo.

## Redes WiFi guardadas y reconexión Bluetooth

El firmware guarda hasta 5 redes Wi-Fi que hayan conectado correctamente en
NVS (`wifisave` / `networks`). Al iniciar intenta las redes guardadas que estén
disponibles, ordenadas por intensidad de señal; si el equipo se mueve de lugar
y vuelve a una ubicación anterior, se reconecta automáticamente sin volver a
pedir la contraseña. También importa la red que ya estuviera guardada por
WiFiManager antes de actualizar el firmware.

Si no hay redes guardadas o ninguna está disponible, el dispositivo mantiene
activo el portal `ECOVERMIC` y enciende el servicio Bluetooth de desarrollo
`MINIVERMIC_<ID>` con el mismo protocolo de aprovisionamiento que usa el botón
"Reconectar dispositivo" de la app (Protocomm Security 1 sin PoP, UUID
`1775244d-6b43-439b-877c-060f2d9bed07`, endpoints `device-info` y
`wifi-config`). Las credenciales nuevas se prueban primero y solo se guardan
cuando la conexión tiene éxito. El servicio Bluetooth se apaga unos segundos
después de conectar para ahorrar energía y se vuelve a encender si se pierde
la red.

> Este aprovisionamiento BLE es de desarrollo: no usa PoP y no debe
> considerarse autenticación de producción.

La pila Bluetooth aumenta el tamaño del firmware; por eso `platformio.ini` usa
la tabla de particiones `huge_app.csv`. La partición NVS sigue en `0x9000`, por
lo que actualizar el firmware sin borrar la flash conserva las redes y la clave
de telemetría.

## Aprovisionamiento de la clave de telemetría

La clave se guarda como blob de 32 bytes en NVS, namespace `provkeys`, clave
`dev_tel_v1`. Si no existe, el firmware sigue funcionando localmente y la
telemetría queda desactivada.

El firmware implementa por serie los comandos `TELSTATUS` y
`TELSTORE|<ID>|<64 hex>` compatibles con
`..\Ecovermic-ESPIDF\tools\provision_dev_telemetry.ps1`. Para aprovisionar una
placa:

1. Compilar y grabar este firmware con `pio run -t upload`.
2. Conectar el puerto serie y ejecutar el script de aprovisionamiento con el
   `DeviceId` que aparece en el monitor serie (`ESP ID: ...`):

   ```powershell
   pwsh -File ..\Ecovermic-ESPIDF\tools\provision_dev_telemetry.ps1 -DeviceId <ID> -Port COM7
   ```

El script no reemplaza una clave existente ni muestra el secreto. El backend
debe iniciarse con `DEV_TELEMETRY=true` y con la clave configurada mediante
`DEV_TELEMETRY_KEYS` o `DEV_TELEMETRY_KEYS_DIR`, además de
`DEV_DEVICE_LINKING=true` para vincular el dispositivo a una cuenta.

## Compilación

```powershell
pio run
```
