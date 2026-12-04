#!/usr/bin/env python3
"""Experimental bounded NCI player/object snapshot for the exact BPEE ROM."""
from __future__ import annotations
import argparse,hashlib,json,struct,sys
from pathlib import Path
import emerald_map as m
from nci import NciClient,DEFAULT_HOST,DEFAULT_PORT,DEFAULT_TIMEOUT


def read_position(client, attempts=3):
    """Read SaveBlock position without assuming the room uses field avatars."""
    for _ in range(attempts):
        a=m.read_core_memory(client,m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT,12)
        addr=struct.unpack_from('<I',a)[0]
        if not m.EWRAM_BASE<=addr<=m.EWRAM_BASE+m.EWRAM_SIZE-0x3D88:continue
        h1=m.read_core_memory(client,addr,0x34)
        b=m.read_core_memory(client,m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT,12)
        if a!=b:continue
        h2=m.read_core_memory(client,addr,0x34)
        c=m.read_core_memory(client,m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT,12)
        if a!=c or h1!=h2:continue
        iwram=bytearray(m.IWRAM_SIZE);slot=m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT-m.IWRAM_BASE;iwram[slot:slot+12]=a
        ewram=bytearray(m.EWRAM_SIZE);off=addr-m.EWRAM_BASE;ewram[off:off+0x34]=h1
        maps=m.profile_maps(m.load_profile());_,save=m.source_layout_save_block(iwram,ewram,maps)
        md=maps[save.map_group][save.map_num]
        return {'map':{'group':save.map_group,'number':save.map_num,'name':m.readable_name(str(md['name']))},
                'position':{'x':save.x,'y':save.y},
                'warning':'Experimental SaveBlock position; no facing, collision, live objects, menu or focus validation. Reads are not atomic.'}
    raise m.MemoryReadError('position changed or pointer invalid; retry when stable')


def read_player(client, attempts=3):
    size=m.OBJECT_EVENT_COUNT*m.OBJECT_EVENT_SIZE+m.PLAYER_AVATAR_SIZE
    for _ in range(attempts):
        a=m.read_core_memory(client,m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT,12)
        addr=struct.unpack_from('<I',a)[0]
        if not m.EWRAM_BASE<=addr<=m.EWRAM_BASE+m.EWRAM_SIZE-0x3D88:continue
        h1=m.read_core_memory(client,addr,0x34);o1=m.read_core_memory(client,m.BPEE_RETAIL_OBJECT_EVENTS,size)
        b=m.read_core_memory(client,m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT,12)
        if a!=b:continue
        h2=m.read_core_memory(client,addr,0x34);o2=m.read_core_memory(client,m.BPEE_RETAIL_OBJECT_EVENTS,size)
        c=m.read_core_memory(client,m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT,12)
        if a!=c or h1!=h2 or o1!=o2:continue
        iwram=bytearray(m.IWRAM_SIZE);slot=m.BPEE_RETAIL_SAVE_BLOCK1_PTR_SLOT-m.IWRAM_BASE;iwram[slot:slot+12]=a
        ewram=bytearray(m.EWRAM_SIZE);off=addr-m.EWRAM_BASE;ewram[off:off+0x34]=h1
        ob=m.BPEE_RETAIL_OBJECT_EVENTS-m.EWRAM_BASE;ewram[ob:ob+size]=o1
        profile=m.load_profile();maps=m.profile_maps(profile);_,save=m.source_layout_save_block(iwram,ewram,maps)
        md=maps[save.map_group][save.map_num];w,h=int(md['layout_width']),int(md['layout_height'])
        grid=m.BackupMap(0,w+m.MAP_OFFSET_W,h+m.MAP_OFFSET_H,w,h,0)
        actors,avatar=m.source_live_object_events(ewram,save,grid)
        player=next(a for a in actors if a.is_player)
        return {'map':{'group':save.map_group,'number':save.map_num,'name':m.readable_name(str(md['name']))},
                'player':{'x':player.x,'y':player.y,'facing':m.direction_name(player.facing),'elevation':player.elevation,'movement':avatar},
                'actors':[{'local_id':a.local_id,'x':a.x,'y':a.y,'facing':m.direction_name(a.facing),'moving':a.moving} for a in actors if not a.is_player],
                'warning':'Experimental ROM-profile globals; sampled reads are not atomic, NPCs can move and this does not detect menus or prove focus.'}
    raise m.MemoryReadError('player state changed or pointer invalid; retry when stable')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--host',default=DEFAULT_HOST);p.add_argument('--port',type=int,default=DEFAULT_PORT);p.add_argument('--timeout',type=float,default=DEFAULT_TIMEOUT);p.add_argument('--rom-file',type=Path,required=True);p.add_argument('--position-only',action='store_true');args=p.parse_args()
    try:
        if not 1<=args.port<=65535 or args.timeout<=0:raise ValueError('invalid port or timeout')
        if hashlib.sha256(args.rom_file.read_bytes()).hexdigest()!=m.BPEE_RETAIL_SHA256:raise ValueError('requires exact supported BPEE ROM')
        client=NciClient(args.host,args.port,args.timeout)
        print(json.dumps(read_position(client) if args.position_only else read_player(client),ensure_ascii=False,indent=2));return 0
    except (OSError,ValueError,m.MemoryReadError,struct.error) as e:
        print(f'emerald-player: {e}',file=sys.stderr);return 1

if __name__=='__main__':raise SystemExit(main())
