# bake3.py film print name toml
import sys
film, prt, name, toml = sys.argv[1:5]
from spektrafilm_lut_creator.cli import main
main(['build','--from',toml,'--film',film,'--print',prt,'--input','srgb','--output','srgb','--resolution','33','--name',name,'--out','/tmp/spkout'])
