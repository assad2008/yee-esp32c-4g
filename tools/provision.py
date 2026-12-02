"""Trusted USB setup for a 4gwifi gateway. No flash erase or firmware write."""
import argparse
import datetime as dt
import ipaddress
import json
import os
from pathlib import Path
import re
import time


def create_identity(host, addresses):
    from cryptography import x509
    from cryptography.hazmat.primitives import hashes, serialization
    from cryptography.hazmat.primitives.asymmetric import ec
    from cryptography.x509.oid import NameOID, ExtendedKeyUsageOID
    now = dt.datetime.now(dt.timezone.utc)
    ca_key = ec.generate_private_key(ec.SECP256R1())
    board_key = ec.generate_private_key(ec.SECP256R1())
    ca_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, host + " local CA")])
    board_name = x509.Name([x509.NameAttribute(NameOID.COMMON_NAME, host)])

    def builder(subject, issuer, key, days):
        return (x509.CertificateBuilder().subject_name(subject).issuer_name(issuer)
                .public_key(key.public_key()).serial_number(x509.random_serial_number())
                .not_valid_before(now - dt.timedelta(days=1))
                .not_valid_after(now + dt.timedelta(days=days)))

    ca = (builder(ca_name, ca_name, ca_key, 3650)
          .add_extension(x509.BasicConstraints(ca=True, path_length=0), critical=True)
          .add_extension(x509.KeyUsage(False, False, False, False, False, True, True, None, None), True)
          .sign(ca_key, hashes.SHA256()))
    san = [x509.DNSName(host)] + [x509.IPAddress(ipaddress.ip_address(a)) for a in addresses]
    cert = (builder(board_name, ca_name, board_key, 365)
            .add_extension(x509.BasicConstraints(ca=False, path_length=None), True)
            .add_extension(x509.SubjectAlternativeName(san), False)
            .add_extension(x509.ExtendedKeyUsage([ExtendedKeyUsageOID.SERVER_AUTH]), False)
            .sign(ca_key, hashes.SHA256()))
    pem = serialization.Encoding.PEM
    return ca.public_bytes(serialization.Encoding.DER), {
        "cert": cert.public_bytes(pem).decode(),
        "key": board_key.private_bytes(pem, serialization.PrivateFormat.PKCS8,
                                       serialization.NoEncryption()).decode()}


def exchange(port, line, prefix, timeout=12, on_line=None):
    port.write((line + "\n").encode())
    port.flush()
    until = time.monotonic() + timeout
    while time.monotonic() < until:
        result = port.readline().decode("utf-8", "replace").strip()
        if result.startswith(prefix):
            return result[len(prefix):].strip()
        if result and on_line is not None:
            on_line(result)
    raise RuntimeError("设备未应答，请确认已安装本项目固件，并关闭占用串口的监视器。")


def print_wifi_log(line):
    clean = re.sub(r"\x1b\[[0-9;]*m", "", line)
    if re.match(r"^[EWIDV] \(\d+\) (?:wifi|esp_netif_handlers|gateway_wifi):", clean):
        print(clean, flush=True)


def wifi_result(state):
    fields = state.split()
    if len(fields) < 2:
        return None
    result, address = fields[:2]
    if result == "connected" and address != "0.0.0.0":
        return f"已连接并保存。管理地址 http://{address}/home"
    if result == "setup_stop_failed" or result == "radio_failed":
        raise RuntimeError("无线接口切换失败，请重新执行配网。")
    if result == "save_failed":
        raise RuntimeError("已取得地址，但板卡保存 Wi-Fi 配置失败。")
    if result == "rolled_back":
        stage, reason = fields[2:4] if len(fields) >= 4 else ("", "")
        detail = {"2": "认证阶段超时或被路由器断开", "4": "关联阶段超时或被路由器断开",
                  "201": "没有找到目标 Wi-Fi"}.get(reason, "未能连上目标 Wi-Fi")
        if stage == "dhcp":
            detail = "已关联路由器，但 DHCP 未返回 IPv4 地址"
        elif reason and reason != "0":
            detail += f"（reason={reason}）"
        raise RuntimeError(detail + "。原 Wi-Fi 设置已保留。")
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--port", default="COM8")
    sub = parser.add_subparsers(dest="action", required=True)
    tls = sub.add_parser("tls", help="生成并通过 USB 安装本设备证书")
    tls.add_argument("--ip", action="append", default=[], help="加入证书的固定局域网 IP")
    tls.add_argument("--ca", type=Path, required=True, help="新建 CA 公钥证书文件")
    for name in ["info", "setup", "recover-admin"]:
        sub.add_parser(name)
    wifi = sub.add_parser("wifi", help="通过 USB 输入 Wi-Fi，无需连接配网热点")
    wifi.add_argument("--verbose", action="store_true", help="同时显示设备 Wi-Fi 和 DHCP 日志")
    sub.add_parser("cloud", help="从环境变量读取云端配置")
    args = parser.parse_args()
    import serial
    with serial.Serial(args.port, 115200, timeout=.25, write_timeout=5) as port:
        if args.action == "tls":
            host = exchange(port, "info", "GW HOST ")
            if not re.fullmatch(r"4gwifi-[a-f0-9]{4}\.local", host):
                raise RuntimeError("设备主机名无效")
            certificate, identity = create_identity(host, ["192.168.4.1", *args.ip])
            with args.ca.open("xb") as f:
                f.write(certificate)
            if exchange(port, "tls " + json.dumps(identity), "GW TLS ") != "OK":
                raise RuntimeError("设备未保存证书，需重新初始化")
            if args.ip:
                print(f"设备证书已安装，信任 {args.ca} 后访问 https://{args.ip[0]}/")
            else:
                print(f"设备证书已安装，信任 {args.ca}；未指定 --ip，局域网 HTTPS 需换用新的 --ca 文件名并传入设备 IP 重新生成证书。")
        elif args.action == "wifi":
            from getpass import getpass
            candidate = {"ssid": input("2.4 GHz Wi-Fi 名称："), "password": getpass("Wi-Fi 密码（开放网络留空）：")}
            on_line = print_wifi_log if args.verbose else None
            if exchange(port, "wifi " + json.dumps(candidate), "GW WIFI ", on_line=on_line) != "STARTED":
                raise RuntimeError("试连未开始，请检查凭据长度或等待正在进行的试连")
            for _ in range(34):
                time.sleep(2)
                state = exchange(port, "wifi-status", "GW TRIAL ", on_line=on_line)
                result = wifi_result(state)
                if result:
                    print(result)
                    return
            raise RuntimeError("尚未得到试连结果，运行 setup 或查看 USB 日志")
        elif args.action == "cloud":
            config = {key: os.environ[env] for key, env in
                      [("url", "GW_INGEST_URL"), ("device_id", "GW_DEVICE_ID"), ("token", "GW_DEVICE_TOKEN")]}
            config["history_url"] = os.environ.get("GW_HISTORY_URL", "")
            print(exchange(port, "cloud " + json.dumps(config), "GW CLOUD "))
        elif args.action == "info":
            print(exchange(port, "info", "GW HOST "))
        elif args.action == "recover-admin":
            if input("输入设备串口名确认恢复管理员初始密码并撤销会话：") == args.port:
                print(exchange(port, "recover-admin CONFIRM", "GW RECOVERY "))
        else:
            port.write(b"setup\n")
            until = time.monotonic() + 12
            while time.monotonic() < until:
                line = port.readline().decode("utf-8", "replace").strip()
                if line.startswith("4GWIFI SETUP "):
                    print(line)
                    return
                if line.startswith("GW SETUP ERROR "):
                    raise RuntimeError("配网热点启动失败：" + line.removeprefix("GW SETUP ERROR "))
            raise RuntimeError("未收到热点启动结果，请检查串口和板卡日志。")


if __name__ == "__main__":
    try:
        main()
    except (RuntimeError, OSError) as error:
        raise SystemExit(str(error))
