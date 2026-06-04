import numpy as np
c = np.load('/tmp/python_anc/s_filter_coeffs_norm.npy')
c = -c
np.save('/tmp/python_anc/s_filter_coeffs_norm.npy', c)
print('S(z) sign flipped')
