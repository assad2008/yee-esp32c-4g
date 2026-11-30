import importlib.util
from pathlib import Path
import unittest
from cryptography import x509
from cryptography.hazmat.primitives import serialization
from cryptography.x509.oid import ExtendedKeyUsageOID

spec = importlib.util.spec_from_file_location("provision", Path(__file__).resolve().parents[2] / "tools/provision.py")
provision = importlib.util.module_from_spec(spec)
spec.loader.exec_module(provision)


class WifiResultTest(unittest.TestCase):
    def test_report_only_confirmed_address(self):
        self.assertIsNone(provision.wifi_result("testing 0.0.0.0 joining 4"))
        self.assertIsNone(provision.wifi_result("connected 0.0.0.0 online 0"))
        self.assertIn("http://192.168.10.58/home", provision.wifi_result("connected 192.168.10.58 online 0"))

    def test_connection_stage_and_old_firmware(self):
        for status, message in [("joining 2", "认证"), ("joining 4", "关联"), ("joining 201", "没有找到"),
                                ("dhcp 0", "DHCP"), ("", "未能连上")]:
            with self.subTest(status=status), self.assertRaisesRegex(RuntimeError, message):
                provision.wifi_result("rolled_back 0.0.0.0 " + status)

    def test_storage_and_radio_errors(self):
        for status, message in [("save_failed", "保存"), ("setup_stop_failed", "切换"), ("radio_failed", "切换")]:
            with self.subTest(status=status), self.assertRaisesRegex(RuntimeError, message):
                provision.wifi_result(status + " 0.0.0.0")


class CertificateTest(unittest.TestCase):
    def test_usb_bundle_and_trust(self):
        der, pair = provision.create_identity("4gwifi-abcd.local", ["192.168.4.1", "192.168.1.60"])
        ca = x509.load_der_x509_certificate(der)
        cert = x509.load_pem_x509_certificate(pair["cert"].encode())
        cert.verify_directly_issued_by(ca)
        key = serialization.load_pem_private_key(pair["key"].encode(), None)
        self.assertEqual(key.public_key().public_numbers(), cert.public_key().public_numbers())
        names = cert.extensions.get_extension_for_class(x509.SubjectAlternativeName).value
        self.assertEqual(names.get_values_for_type(x509.DNSName), ["4gwifi-abcd.local"])
        self.assertEqual([str(ip) for ip in names.get_values_for_type(x509.IPAddress)], ["192.168.4.1", "192.168.1.60"])
        self.assertIn(ExtendedKeyUsageOID.SERVER_AUTH, cert.extensions.get_extension_for_class(x509.ExtendedKeyUsage).value)
        self.assertLess(len(__import__("json").dumps(pair)), 3890)


if __name__ == "__main__":
    unittest.main()
