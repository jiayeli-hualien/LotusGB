#!/usr/bin/env python3
"""Experimental NCI observations of link-room player objects for one ROM."""
from __future__ import annotations
import argparse,hashlib,json,struct,sys
from pathlib import Path
import emerald_map as m
from emerald_player import read_position
from nci import NciClient,DEFAULT_HOST,DEFAULT_PORT,DEFAULT_TIMEOUT

LINK_ARRAY=0x02032308
LINK_ARRAY_SIZE=16


def decode_links(links,objects,own):
    if len(links)!=LINK_ARRAY_SIZE or len(objects)!=m.OBJECT_EVENT_COUNT*m.OBJECT_EVENT_SIZE:
        raise ValueError('short link or object data')
    players=[];used=set()
    for i in range(4):
        active,link_id,obj_id,mode=links[i*4:i*4+4]
        if not active:continue
        if active!=1 or link_id!=i or obj_id>=m.OBJECT_EVENT_COUNT or obj_id in used:
            raise ValueError('invalid or duplicate link object mapping')
        used.add(obj_id);off=obj_id*m.OBJECT_EVENT_SIZE
        flags=struct.unpack_from('<I',objects,off)[0]
        if not flags&1:raise ValueError('link object not active')
        x,y=struct.unpack_from('<hh',objects,off+0x10);x-=m.MAP_OFFSET;y-=m.MAP_OFFSET
        facing=m.direction_name(objects[off+0x19])
        if facing=='unknown':raise ValueError('unknown link facing')
        players.append({'link_id':link_id,'object_id':obj_id,'x':x,'y':y,'facing':facing,'movement_mode':mode,'local':(x,y)==(own['x'],own['y'])})
    if len(players)!=2 or sum(p['local'] for p in players)!=1:
        raise ValueError('expected two distinct link players including local position')
    return players


def read_links(client,attempts=3):
    for _ in range(attempts):
        before=read_position(client)
        if (before['map']['group'],before['map']['number'])!=(25,25):raise ValueError('not in the validated Trade Center')
        a=m.read_core_memory(client,LINK_ARRAY,LINK_ARRAY_SIZE);ob=m.read_core_memory(client,m.BPEE_RETAIL_OBJECT_EVENTS,m.OBJECT_EVENT_COUNT*m.OBJECT_EVENT_SIZE)
        b=m.read_core_memory(client,LINK_ARRAY,LINK_ARRAY_SIZE);oa=m.read_core_memory(client,m.BPEE_RETAIL_OBJECT_EVENTS,m.OBJECT_EVENT_COUNT*m.OBJECT_EVENT_SIZE)
        after=read_position(client)
        if a!=b or ob!=oa or before['position']!=after['position'] or before['map']!=after['map']:continue
        players=decode_links(a,ob,before['position'])
        used={p['object_id'] for p in players}
        npcs=[]
        for index in range(m.OBJECT_EVENT_COUNT):
            if index in used:continue
            segment=ob[index*m.OBJECT_EVENT_SIZE:(index+1)*m.OBJECT_EVENT_SIZE]
            npcs.extend({'object_id':index,'local_id':actor.local_id,'x':actor.x,'y':actor.y,'moving':actor.moving}
                        for actor in m.parse_actors(segment,25,25,12,9))
        return {'map':before['map'],'players':players,'npcs':npcs,
                'warning':'Experimental exact-ROM Trade Center globals; repeated reads are not atomic and positions can change immediately afterward.'}
    raise m.MemoryReadError('link objects or local position changed during reads')


def main():
    p=argparse.ArgumentParser(description=__doc__);p.add_argument('--host',default=DEFAULT_HOST);p.add_argument('--port',type=int,default=DEFAULT_PORT);p.add_argument('--timeout',type=float,default=DEFAULT_TIMEOUT);p.add_argument('--rom-file',type=Path,required=True);args=p.parse_args()
    try:
        if not 1<=args.port<=65535 or args.timeout<=0:raise ValueError('invalid port or timeout')
        if hashlib.sha256(args.rom_file.read_bytes()).hexdigest()!=m.BPEE_RETAIL_SHA256:raise ValueError('requires exact supported BPEE ROM')
        print(json.dumps(read_links(NciClient(args.host,args.port,args.timeout)),ensure_ascii=False,indent=2));return 0
    except (OSError,ValueError,m.MemoryReadError,struct.error) as e:
        print(f'emerald-link-players: {e}',file=sys.stderr);return 1

if __name__=='__main__':raise SystemExit(main())
