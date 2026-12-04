#!/usr/bin/env python3
"""Read an experimental Emerald text buffer via NCI; it may be stale or hidden."""
from __future__ import annotations
import argparse
import hashlib
import json
import sys
from pathlib import Path
from emerald_map import BPEE_RETAIL_SHA256, MemoryReadError, read_core_memory
from nci import DEFAULT_HOST, DEFAULT_PORT, DEFAULT_TIMEOUT, NciClient

# Experimental candidate for gStringVar4, specific to the exact ROM hash.
TEXT_BUFFER = 0x02021FC4
TEXT_BUFFER_SIZE = 0x3E8
SPECIAL = {0x00:' ',0x1B:'é',0xAB:'!',0xAC:'?',0xAD:'.',0xAE:'-',0xB0:'…',0xB1:'“',0xB2:'”',0xB4:"'",0xB5:'♂',0xB6:'♀',0xB8:',',0xBA:'/',0xF0:':'}


def decode(data: bytes) -> dict:
    out=[]; pages=[]
    for byte in data:
        if byte == 0xFF:
            pages.append(''.join(out))
            return {'pages':pages,'terminated':True}
        if byte in (0xFA,0xFB):
            pages.append(''.join(out));out=[];continue
        if byte==0xFE:out.append('\n');continue
        if byte in SPECIAL:out.append(SPECIAL[byte]);continue
        if 0xA1<=byte<=0xAA:out.append(chr(ord('0')+byte-0xA1));continue
        if 0xBB<=byte<=0xD4:out.append(chr(ord('A')+byte-0xBB));continue
        if 0xD5<=byte<=0xEE:out.append(chr(ord('a')+byte-0xD5));continue
        # Do not guess control-code lengths, placeholders, or unsupported glyphs.
        raise ValueError(f'unsupported text byte 0x{byte:02X}; refusing partial decode')
    raise ValueError('text buffer has no terminator')


def read_stable(client: NciClient, attempts: int = 3) -> bytes:
    for _ in range(attempts):
        a=read_core_memory(client,TEXT_BUFFER,TEXT_BUFFER_SIZE)
        b=read_core_memory(client,TEXT_BUFFER,TEXT_BUFFER_SIZE)
        if a == b:return a
    raise MemoryReadError('text buffer changed during repeated reads')


def main():
    p=argparse.ArgumentParser(description=__doc__)
    p.add_argument('--host',default=DEFAULT_HOST);p.add_argument('--port',type=int,default=DEFAULT_PORT)
    p.add_argument('--timeout',type=float,default=DEFAULT_TIMEOUT);p.add_argument('--rom-file',type=Path,required=True)
    args=p.parse_args()
    try:
        if not 1<=args.port<=65535 or args.timeout<=0:raise ValueError('invalid port or timeout')
        if hashlib.sha256(args.rom_file.read_bytes()).hexdigest()!=BPEE_RETAIL_SHA256:
            raise ValueError('requires exact supported BPEE ROM')
        result=decode(read_stable(NciClient(args.host,args.port,args.timeout)))
        result.update(source='experimental gStringVar4 candidate',visible=None,
                      warning='Buffer content can be stale, hidden, or contain later dialog pages; do not treat it as a visible-screen assertion.')
        print(json.dumps(result,ensure_ascii=False,indent=2));return 0
    except (OSError,ValueError,MemoryReadError) as exc:
        print(f'emerald-text: {exc}',file=sys.stderr);return 1

if __name__=='__main__':raise SystemExit(main())
