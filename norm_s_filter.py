"""Normalize S(z) coefficients so LMS converges properly"""
import numpy as np

coeffs = np.load('/tmp/python_anc/s_filter_coeffs.npy')
print(f'Original: peak={np.max(np.abs(coeffs)):.6f} at idx={np.argmax(np.abs(coeffs))}')

# Normalize: scale so peak = 1.0
peak = np.max(np.abs(coeffs))
if peak > 1e-10:
    coeffs = coeffs / peak

print(f'Normalized: peak={np.max(np.abs(coeffs)):.6f}')
np.save('/tmp/python_anc/s_filter_coeffs_norm.npy', coeffs)

# Update config to use normalized
with open('/tmp/python_anc/config.py', 'r') as f:
    content = f.read()

content = content.replace(
    "saved = np.load('/tmp/python_anc/s_filter_coeffs.npy')",
    "saved = np.load('/tmp/python_anc/s_filter_coeffs_norm.npy')"
)

with open('/tmp/python_anc/config.py', 'w') as f:
    f.write(content)

print('Config updated to use normalized S(z)')
