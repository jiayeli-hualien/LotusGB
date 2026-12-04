import struct,unittest
import emerald_link_players as p
import emerald_map as m

class LinkTests(unittest.TestCase):
    def setUp(self):
        self.link=bytearray([1,0,1,0,1,1,2,0]+[0]*8);self.ob=bytearray(576)
        for idx,x,y in ((1,5,7),(2,6,8)):
            off=idx*36;struct.pack_into('<I',self.ob,off,1);struct.pack_into('<hh',self.ob,off+16,x+7,y+7);self.ob[off+25]=2
    def test_decode_local_and_peer(self):
        result=p.decode_links(self.link,self.ob,{'x':5,'y':7})
        self.assertEqual([(a['x'],a['y'],a['local']) for a in result],[(5,7,True),(6,8,False)])
    def test_duplicate_and_missing_local_rejected(self):
        self.link[6]=1
        with self.assertRaisesRegex(ValueError,'duplicate'):p.decode_links(self.link,self.ob,{'x':5,'y':7})
        self.link[6]=2
        with self.assertRaisesRegex(ValueError,'including local'):p.decode_links(self.link,self.ob,{'x':0,'y':0})

if __name__=='__main__':unittest.main()
