#!/usr/bin/env python3
"""Packs an identity for the test eUICC into IDENT.DAT.

    python tools/esim/mkident.py CERTS -o IDENT.DAT            the test eUICC of SGP.26
    python tools/esim/mkident.py CERTS -o IDENT.DAT --eid N    another EID, its own new key

CERTS is a directory with the open test certificates of GSMA SGP.26, NIST P-256:
CERT_CI_ECDSA_NIST.der, CERT_EUM_ECDSA_NIST.der, CERT_EUICC_ECDSA_NIST.der and
SK_EUICC_ECDSA_NIST.pem (SK_EUM_ECDSA_NIST.pem instead of the last two for --eid).
They come with SGP.26 itself and with freeEUICC-HW, certs/sgp26-v3.0.  Neither
the keys nor IDENT.DAT belong in this repository.

An EID is 32 digits; the test EUM may give out those that begin with 89049032.
With 30 digits the last two, the check, are worked out.

Copyright (c) 2026 ArgonOS contributors.  SPDX-License-Identifier: Apache-2.0
"""
import argparse, datetime, os, sys
from cryptography import x509
from cryptography.hazmat.primitives import hashes, serialization
from cryptography.hazmat.primitives.asymmetric import ec


def tlv(tag, value):
    n = len(value)
    size = bytes([n]) if n < 128 else bytes([0x81, n]) if n < 256 else bytes([0x82, n >> 8, n & 255])
    return bytes([tag]) + size + value


def eid_of(text):
    if not text.isdigit() or len(text) not in (30, 32) or not text.startswith("89049032"):
        sys.exit("an EID is 32 digits (30 without the check) and begins with 89049032")
    whole = text[:30] + "%02d" % (98 - int(text[:30] + "00") % 97)
    if len(text) == 32 and text != whole:
        sys.exit(f"the check digits of {text} are wrong: {whole}")
    return whole


def issue(eum, eum_key, eid):
    name = x509.oid.NameOID
    key = ec.generate_private_key(ec.SECP256R1())
    subject = x509.Name([x509.NameAttribute(name.COUNTRY_NAME, "ES"), x509.NameAttribute(name.ORGANIZATION_NAME, "RSP Test EUM"),
                         x509.NameAttribute(name.SERIAL_NUMBER, eid), x509.NameAttribute(name.COMMON_NAME, "ArgonOS test eUICC")])
    ski = eum.extensions.get_extension_for_class(x509.SubjectKeyIdentifier).value
    usage = x509.KeyUsage(True, *[False] * 8)
    role = x509.PolicyInformation(x509.ObjectIdentifier("2.23.146.1.2.1.1"), None)
    cert = (x509.CertificateBuilder().subject_name(subject).issuer_name(eum.subject).public_key(key.public_key())
            .serial_number(x509.random_serial_number()).not_valid_before(datetime.datetime(2020, 4, 1, 9, 48, 58))
            .not_valid_after(eum.not_valid_after_utc.replace(tzinfo=None))
            .add_extension(x509.AuthorityKeyIdentifier.from_issuer_subject_key_identifier(ski), False)
            .add_extension(x509.SubjectKeyIdentifier.from_public_key(key.public_key()), False)
            .add_extension(usage, True).add_extension(x509.CertificatePolicies([role]), True)
            .sign(eum_key, hashes.SHA256()))
    return cert.public_bytes(serialization.Encoding.DER), key


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("certs")
    p.add_argument("-o", "--out", required=True)
    p.add_argument("--eid")
    a = p.parse_args()
    read = lambda name: open(os.path.join(a.certs, name), "rb").read()
    secret = lambda name: serialization.load_pem_private_key(read(name), None)
    ci, eum = read("CERT_CI_ECDSA_NIST.der"), read("CERT_EUM_ECDSA_NIST.der")
    if a.eid:
        own, key = issue(x509.load_der_x509_certificate(eum), secret("SK_EUM_ECDSA_NIST.pem"), eid_of(a.eid))
    else:
        own, key = read("CERT_EUICC_ECDSA_NIST.der"), secret("SK_EUICC_ECDSA_NIST.pem")
    number = key.private_numbers().private_value.to_bytes(32, "big")
    data = tlv(0xE0, tlv(0xC0, ci) + tlv(0xC1, eum) + tlv(0xC2, own) + tlv(0xC3, number))
    if len(data) > 2048:
        sys.exit("too large for the card")
    open(a.out, "wb").write(data)
    eid = x509.load_der_x509_certificate(own).subject.get_attributes_for_oid(x509.oid.NameOID.SERIAL_NUMBER)[0].value
    print(f"{a.out}: {len(data)} bytes, EID {eid}")


main()
