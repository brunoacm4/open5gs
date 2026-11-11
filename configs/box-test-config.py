#!/usr/bin/env python3
# PANIC (notes/adr/0006): the test config of a suite that starts the AMF+SMF box, as the product runs it.
#
# - Every NF client points at the NRF instead of the SCP, and no_scp is set: with an SCP configured, Open5GS sends
#   requests to a known client through the SCP (lib/sbi/path.c, ogs_sbi_send_request_to_client), so the box's
#   in-process shortcut would never run.
# - box.sbi_in_process turns the shortcut on (technique T2, notes/adr/0004).
#
# Fails, and so fails the set-up, if the stock config no longer has the expected form.
#
# Use: box-test-config.py <stock config> <output>
import sys

SCP_CLIENT = '      scp:\n        - uri: http://127.0.0.200:7777'
NRF_CLIENT = '      nrf:\n        - uri: http://127.0.0.10:7777'


def main(src, dst):
    with open(src) as f:
        text = f.read()

    if '#    no_scp: true' in text:
        text = text.replace('#    no_scp: true', '    no_scp: true')
    elif '\n    no_scp: true' not in text:
        sys.exit(f'{src}: no "no_scp" line to set')
    text = text.replace(SCP_CLIENT, NRF_CLIENT)

    left = [l for l in text.splitlines() if '127.0.0.200:7777' in l and not l.lstrip().startswith('#')]
    if left:
        sys.exit(f'{src}: SCP clients left: {left}')
    if '\nbox:' in text:
        sys.exit(f'{src}: already has a box section')

    text += '\n# PANIC: the box with technique T2 (notes/adr/0006)\nbox:\n  sbi_in_process: true\n'

    with open(dst, 'w') as f:
        f.write(text)


if __name__ == '__main__':
    main(sys.argv[1], sys.argv[2])
