import rawpy, numpy as np, sys
from PIL import Image
D='/mnt/user-data/uploads/EOS_DIGITAL/DCIM/100EOS5D/'
for n in range(9939,9945):
    r=rawpy.imread(D+f'IMG_{n}.CR2')
    print(n, 'wb',np.round(r.camera_whitebalance,3), 'daylight',np.round(r.daylight_whitebalance,3), r.sizes.width, r.sizes.height, 'black',r.black_level_per_channel,'white',r.white_level)
    lin=r.postprocess(use_camera_wb=True, no_auto_bright=True, gamma=(1,1), output_bps=16, output_color=rawpy.ColorSpace.sRGB, user_flip=0, half_size=True, highlight_mode=rawpy.HighlightMode.Clip)
    np.save(f'/tmp/canon/raw_{n}.npy', lin)
    j=Image.open(D+f'IMG_{n}.JPG'); print('  jpg',j.size, lin.shape)
