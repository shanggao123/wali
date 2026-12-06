"""Validate an unsigned ESP-IDF S3 application and its embedded OTA identity."""
import hashlib
import re
import struct

BOARDS = {"wali-main-v1": ("xiaozhi", 0x3F0000, "mainboard"),
          "wali-eyes-v1": ("esp32cam_round_lcd_test", 0x300000, "cam")}


def inspect_image(data: bytes, board: str):
    if board not in BOARDS:
        raise ValueError("未知板型")
    project, limit, device_type = BOARDS[board]
    if not 1024 <= len(data) <= limit or data[0] != 0xE9:
        raise ValueError("不是有效的应用 BIN，或超出 OTA 分区")
    if not 1 <= data[1] <= 16 or struct.unpack_from("<H", data, 12)[0] != 9:
        raise ValueError("固件必须面向 ESP32-S3")
    offset, checksum = 24, 0xEF
    for _ in range(data[1]):
        if offset + 8 > len(data):
            raise ValueError("镜像段头截断")
        length = struct.unpack_from("<I", data, offset + 4)[0]
        offset += 8
        if offset + length > len(data):
            raise ValueError("镜像数据截断")
        for byte in data[offset:offset + length]:
            checksum ^= byte
        offset += length
    checksum_offset = offset | 15
    if checksum_offset >= len(data) or data[checksum_offset] != checksum:
        raise ValueError("镜像校验失败")
    end = checksum_offset + 1
    if data[23] != 1 or len(data) != end + 32:
        raise ValueError("要求带 SHA-256 的独立应用镜像；不接受合并 Flash 镜像")
    if hashlib.sha256(data[:end]).digest() != data[end:]:
        raise ValueError("镜像 SHA-256 校验失败")
    if struct.unpack_from("<I", data, 32)[0] != 0xABCD5432:
        raise ValueError("缺少 ESP-IDF 应用描述")
    def field(start):
        return data[start:start + 32].split(b"\0", 1)[0].decode("utf-8", "strict")
    version, actual_project = field(48), field(80)
    if actual_project != project:
        raise ValueError("项目名称不匹配")
    if not re.fullmatch(r"[0-9]+(?:\.[0-9]+){1,3}", version):
        raise ValueError("云端固件版本必须是数字版本，例如 2.3.0")
    marker = f"WALI_CLOUD_OTA_V1|{board}|1|".encode()
    if marker not in data:
        raise ValueError("缺少匹配的板型、任务协议及配置兼容标识")
    return dict(board=board, device_type=device_type, version=version,
                project_name=project, chip="esp32s3", protocol=1, config_schema=1,
                size=len(data), sha256=hashlib.sha256(data).hexdigest(),
                elf_sha=data[176:208].hex())


def version_tuple(value):
    parts = [int(p) for p in value.split(".")]
    return tuple((parts + [0] * 4)[:4])
