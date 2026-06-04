"""Deploy and test Python ANC on Raspberry Pi"""
import paramiko
import sys
import os
import time

PI_HOST = "192.168.137.22"
PI_USER = "pi"
PI_PASS = "123"

def ssh_cmd(ssh, cmd, timeout=30):
    """Run a command on the remote host and return stdout"""
    print(f"  $ {cmd}")
    stdin, stdout, stderr = ssh.exec_command(cmd, timeout=timeout)
    out = stdout.read().decode(errors='replace')
    err = stderr.read().decode(errors='replace')
    if err:
        print(f"  stderr: {err.strip()}")
    return out.strip()

def main():
    print("=" * 55)
    print("  Python ANC — 部署到树莓派")
    print("=" * 55)
    
    # Connect
    print("\n[1] 连接树莓派...")
    ssh = paramiko.SSHClient()
    ssh.set_missing_host_key_policy(paramiko.AutoAddPolicy())
    
    for user in ["pi", "root", "123"]:
        try:
            ssh.connect(PI_HOST, username=user, password=PI_PASS, timeout=8)
            print(f"  ✓ 已连接 (用户: {user})")
            break
        except paramiko.AuthenticationException:
            continue
        except Exception as e:
            print(f"  ✗ {user}: {e}")
            continue
    else:
        print("  ✗ 无法连接, 请检查 IP/密码/用户名")
        print("  尝试过的用户: pi, root, 123")
        return 1
    
    # Check environment
    print("\n[2] 检查环境...")
    out = ssh_cmd(ssh, "uname -a")
    print(f"  {out}")
    out = ssh_cmd(ssh, "cat /proc/device-tree/model 2>/dev/null || echo 'unknown'")
    print(f"  {out}")
    out = ssh_cmd(ssh, "python3 --version 2>&1")
    print(f"  {out}")
    
    # Check numpy/sounddevice
    out = ssh_cmd(ssh, "python3 -c 'import numpy; print(\"numpy\", numpy.__version__)' 2>&1")
    print(f"  {out}")
    
    if "ModuleNotFoundError" in out or "No module" in out:
        print("\n[3] 安装依赖...")
        ssh_cmd(ssh, "pip3 install numpy sounddevice 2>&1", timeout=120)
    
    # Check audio devices
    print("\n[4] 音频设备...")
    out = ssh_cmd(ssh, "python3 -c \"import sounddevice; print(sounddevice.query_devices())\" 2>&1", timeout=15)
    print(f"  {out}")
    
    # Check ALSA
    out = ssh_cmd(ssh, "cat /proc/asound/cards 2>/dev/null || echo 'no alsa'")
    print(f"  ALSA cards:\n  {out}")
    out = ssh_cmd(ssh, "arecord -l 2>&1 | head -20")
    print(f"  {out}")
    
    # Upload python_anc files
    print("\n[5] 上传 ANC 代码...")
    sftp = ssh.open_sftp()
    try:
        sftp.mkdir("/tmp/python_anc")
    except:
        pass
    
    local_dir = "python_anc"
    for fname in ["config.py", "dsp.py", "audio_engine.py", "sec_path.py", "main.py", "requirements.txt"]:
        local_path = os.path.join(local_dir, fname)
        remote_path = f"/tmp/python_anc/{fname}"
        sftp.put(local_path, remote_path)
        print(f"  ✓ {fname}")
    sftp.close()
    
    # Run basic import test
    print("\n[6] 导入测试...")
    out = ssh_cmd(ssh, "cd /tmp/python_anc && python3 -c \"from dsp import FxLMSFilter, DCRemoval; import config; f = FxLMSFilter(256, config.S_FILTER_COEFFS, 0.05, 0.99999); print('FxLMS OK, step:', f.step(0.1, 0.05))\" 2>&1")
    print(f"  {out}")
    
    # Run device list
    print("\n[7] ANC 设备列表...")
    out = ssh_cmd(ssh, "cd /tmp/python_anc && timeout 5 python3 main.py devices 2>&1 || true")
    print(f"  {out}")
    
    # Try running ANC briefly (3 seconds)
    print("\n[8] 实时 ANC 测试 (3秒)...")
    print("  注意: 需要 WM8960 HAT 连接, 否则会失败")
    out = ssh_cmd(ssh, "cd /tmp/python_anc && timeout 5 python3 main.py run --duration 3 2>&1 || true", timeout=15)
    print(f"  {out}")
    
    ssh.close()
    print("\n" + "=" * 55)
    print("  部署完成")
    print("=" * 55)

if __name__ == "__main__":
    main()
