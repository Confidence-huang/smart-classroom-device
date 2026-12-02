"""Build per-device data from existing private settings; never embed it in C/HEX."""
from pathlib import Path
import argparse
import binascii
import json
import re
import ssl
import struct


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--legacy-compat', action='store_true')
    parser.add_argument('--remote-control', action='store_true',
                        help='Enable after confirming this Broker rejects retained commands and permits device cmd/ack ACLs')
    parser.add_argument('--fan-levels-v11', action='store_true',
                        help='Advertise v1.1 only after MQTT consumers accept both versions')
    parser.add_argument('--diag-settings', type=Path,
                        help='Private JSON with the HTTPS DNS name (host) and a separate device token (token)')
    args = parser.parse_args()
    if args.fan_levels_v11 and not args.remote_control:
        parser.error('--fan-levels-v11 requires --remote-control')
    private = Path(__file__).resolve().parents[1] / '.private'
    settings = json.loads((private / 'recovered-settings.json').read_text(encoding='utf-8'))
    ca = (private / 'recovered-ca-0.pem').read_bytes()
    ssl.PEM_cert_to_DER_cert(ca.decode('ascii'))
    if not 0 < len(ca) <= 4096 or settings['MQTT_PORT'] != 8883:
        raise ValueError('Invalid CA size or TLS port')

    def field(value, size):
        data = str(value).encode('ascii')
        if not 0 < len(data) < size or any(x < 32 or x > 126 or x in (34, 92) for x in data):
            raise ValueError('Unsupported configuration field; value omitted')
        return data + bytes(size - len(data))

    if not re.fullmatch(r'[a-z0-9][a-z0-9_-]{0,31}', settings['DEVICE_ID']):
        raise ValueError('Invalid device ID')
    payload = (field(settings['MQTT_HOST'], 128) + field(settings['MQTT_USER'], 128)
               + field(settings['MQTT_PASSWORD'], 128) + field(settings['DEVICE_ID'], 33)
               + struct.pack('<HH', settings['MQTT_PORT'], len(ca)) + ca)
    if args.legacy_compat:
        topic = settings['MQTT_TOPIC']
        if not topic.startswith('classroom/') or '+' in topic or '#' in topic:
            raise ValueError('Unexpected compatibility topic')
        if not re.fullmatch(r'[a-z0-9][a-z0-9_-]{0,31}', settings['ROOM_ID']):
            raise ValueError('Invalid room ID')
        payload += field(topic, 128) + field(settings['ROOM_ID'], 33)
    if args.remote_control:
        # A separate marker gives the same firmware a binary compatibility mode.
        payload += b'\xd4' if args.fan_levels_v11 else b'\xd3'
    record = b'EVNET01\0' + struct.pack('<II', len(payload), binascii.crc32(payload)) + payload
    destination = private / 'network-config.bin'
    if args.diag_settings:
        # Offset 6144 is beyond every EVNET01 variant and stays inside the existing 8 KiB region.
        diag = json.loads(args.diag_settings.read_text(encoding='utf-8'))
        host, token = diag['host'], diag['token']
        if not re.fullmatch(r'[a-zA-Z0-9][a-zA-Z0-9.-]{1,125}[a-zA-Z0-9]', host) or '.' not in host:
            raise ValueError('Invalid HTTPS DNS name')
        if not re.fullmatch(r'[a-zA-Z0-9_-]{32,128}', token) or token == settings['MQTT_PASSWORD']:
            raise ValueError('Invalid or reused diagnostic token')
        diag_record = field(host, 128) + field(token, 129)
        record = record.ljust(6144, b'\xff') + b'EVDIAG1\0' + struct.pack(
            '<II', len(diag_record), binascii.crc32(diag_record)
        ) + diag_record
        destination = private / 'network-config-diag.bin'
        with destination.open('xb') as file:
            file.write(record)
    else:
        destination.write_bytes(record)
    print(json.dumps({'private_record_bytes': len(record), 'legacy_compatibility': args.legacy_compat,
                      'remote_control': args.remote_control, 'mqtt_version': '1.1.0' if args.fan_levels_v11 else '1.0.0',
                      'https_diagnostics': bool(args.diag_settings), 'values_logged': False, 'flash_written': False}))


if __name__ == '__main__':
    main()
