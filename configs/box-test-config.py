#!/usr/bin/env python3
# PANIC (notes/adr/0006, 0009): the test config of a suite that starts the boxes, as the product runs them.
#
# - No SCP and no NRF (no_scp, no_nrf): with an SCP configured, Open5GS sends requests to a known client through the
#   SCP (lib/sbi/path.c, ogs_sbi_send_request_to_client), so the boxes' in-process shortcut would never run; and the
#   UDM+AUSF+UDR box runs only with no NRF (src/box/udm-ausf-udr.c).
# - Every NF finds its peers in sbi.client.peers (notes/adr/0008), as in the lab's product
#   (lab/variantes/subscriber-security): the AMF finds the AUSF and the UDM at the second box, which answers at the
#   UDM's address; the second box finds its own parts there; the PCF finds the UDR there too. An AMF after the first
#   one (the transfer suites) also gets the first AMF, which is the AMF+SMF box, as its AMF and SMF peer. The first
#   AMF gets no AMF peer: the box refuses a peer of its parts' types that is not itself (src/box/box.c).
# - box.sbi_in_process turns the shortcut on (technique T2, notes/adr/0004).
#
# --keep-nrf, for the suites that need the NRF (Bruno, 2026-12-07: they stay on the first box, with the reason written
# down; configs/meson.build lists them): no SCP, the clients point at the NRF, and the test app starts the separate
# AUSF, UDM and UDR, because the second box runs only with no NRF.
#
# With BOX_NO_UDM_REGISTRATION=1 in the environment of meson setup, the box section also sets no_udm_registration
# (notes/adr/0010), to run the suites with the AMF+SMF box not registering with the UDM.
#
# Fails, and so fails the set-up, if the stock config no longer has the expected form.
#
# Use: box-test-config.py [--keep-nrf] <stock config> <output>
import os
import re
import sys

SCP_CLIENT = '      scp:\n        - uri: http://127.0.0.200:7777\n'
NRF_CLIENT = '      nrf:\n        - uri: http://127.0.0.10:7777\n'


def server(block):
    m = re.search(r'\n  sbi:\n    server:\n +- address: (\S+)\n', block)
    return m.group(1) if m else None


def peers_block(peers):
    return '      peers:\n' + ''.join(
        f'        - type: {t}\n          uri: http://{a}:7777\n' for t, a in peers)


def set_parameter(src, text, name):
    if f'#    {name}: true' in text:
        return text.replace(f'#    {name}: true', f'    {name}: true')
    if f'\n    {name}: true' not in text:
        sys.exit(f'{src}: no "{name}" line to set')
    return text


def main(src, dst, keep_nrf):
    with open(src) as f:
        text = f.read()

    text = set_parameter(src, text, 'no_scp')
    text = text.replace(SCP_CLIENT, NRF_CLIENT)
    if not keep_nrf:
        text = peers(src, set_parameter(src, text, 'no_nrf'))

    live = [l for l in text.splitlines() if not l.lstrip().startswith('#')]
    left = [l for l in live if '127.0.0.200:7777' in l]
    if left:
        sys.exit(f'{src}: SCP clients left: {left}')
    if '\nbox:' in text:
        sys.exit(f'{src}: already has a box section')

    text += '\n# PANIC: the boxes with technique T2 (notes/adr/0006)\nbox:\n  sbi_in_process: true\n'
    if os.environ.get('BOX_NO_UDM_REGISTRATION') == '1':
        text += '  no_udm_registration: true\n'

    with open(dst, 'w') as f:
        f.write(text)


def peers(src, text):
    """Every NRF client becomes the NF's static peers, or goes."""

    # Top-level sections, in order: the AMF's may repeat (one per AMF instance)
    blocks = re.split(r'(?m)^(?=[a-z_]+:)', text)
    name = lambda b: b.split(':', 1)[0]
    addr = {}
    for b in blocks:
        if name(b) not in addr and server(b):
            addr[name(b)] = server(b)
    for nf in ('amf', 'udm', 'pcf', 'nssf', 'bsf'):
        if nf not in addr:
            sys.exit(f'{src}: no SBI server for {nf}')

    amfs = 0
    out = []
    for b in blocks:
        nf = name(b)
        peers = []
        if nf == 'amf':
            peers = [('AUSF', addr['udm']), ('UDM', addr['udm']), ('NSSF', addr['nssf']), ('PCF', addr['pcf'])]
            if amfs:
                peers += [('AMF', addr['amf']), ('SMF', addr['amf'])]
            amfs += 1
        elif nf == 'udm':
            peers = [('UDM', addr['udm']), ('UDR', addr['udm'])]
        elif nf == 'pcf':
            peers = [('UDR', addr['udm']), ('BSF', addr['bsf'])]
        if NRF_CLIENT in b:
            b = b.replace(NRF_CLIENT, peers_block(peers) if peers else '')
            # A client left with nothing under it goes too
            b = re.sub(r'\n    client:\n(?!      )', '\n', b)
        elif peers:
            sys.exit(f'{src}: {nf} has no NRF client to replace with its peers')
        out.append(b)
    text = ''.join(out)

    if [l for l in text.splitlines() if l == '      nrf:']:
        sys.exit(f'{src}: NRF clients left')
    return text


if __name__ == '__main__':
    args = sys.argv[1:]
    keep_nrf = args[:1] == ['--keep-nrf']
    main(*args[keep_nrf:], keep_nrf)
