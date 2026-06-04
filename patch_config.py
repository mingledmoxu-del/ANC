"""Patch config.py on Pi to use measured S(z) coefficients"""
import numpy as np
import re

# Load measured S(z)
coeffs = np.load('/tmp/python_anc/s_filter_coeffs.npy')
print(f'Loaded S(z): {len(coeffs)} taps, peak idx={np.argmax(np.abs(coeffs))}')

# Read current config
with open('/tmp/python_anc/config.py', 'r') as f:
    content = f.read()

# Replace _default_s_filter function body
old = r'def _default_s_filter\(\) -> np\.ndarray:\n    arr = np\.zeros\(FX_FILTER_LENGTH, dtype=np\.float32\)\n    arr\[6\] = 1\.0.*?\n    return arr'
new = '''def _default_s_filter() -> np.ndarray:
    arr = np.zeros(FX_FILTER_LENGTH, dtype=np.float32)
    saved = np.load('/tmp/python_anc/s_filter_coeffs.npy')
    L = min(len(saved), FX_FILTER_LENGTH)
    arr[:L] = saved[:L]
    return arr'''

content = re.sub(old, new, content, flags=re.DOTALL)

with open('/tmp/python_anc/config.py', 'w') as f:
    f.write(content)

print('Config patched with measured S(z)!')
