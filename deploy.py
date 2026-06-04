#!/usr/bin/env python3
"""
Python ANC 一键部署脚本
======================
使用 paramiko SSH 到树莓派和 Ubuntu 服务器，
上传代码、安装依赖、运行测试。
"""

import paramiko
import socket
import os
import sys
import time

# ============================================================
# 配置
# ============================================================
TARGETS = [
    {
        "name": "Raspberry Pi",
        "host": "192.168.137.22",
        "users": ["omo"],
        "password": "123",
    },
    {
        "name": "Ubuntu Server",
        "host": "192.168.137.87",
        "users": ["omo"],
        "password": "123",
    },
]

LOCAL_DIR = "python_anc"
REMOTE_DIR = "/tmp/python_anc"


# ============================================================
# SSH 连接
# ============================================================
def connect(target):
    """Try to connect to a target, trying each user."""
    host = target["host"]
    
    for user in target["users"]:
        try:
            ssh = paramiko.SSHClient()
            ssh.set_missing_host_key_policy(paramiko.AutoAddPolicy())
            ssh.connect(
                host, username=user, password=target["password"],
                timeout=8, allow_agent=False, look_for_keys=False,
            )
            print(f"  ✓ 已连接 {host} (用户: {user})")
            return ssh, user
        except paramiko.AuthenticationException:
            print(f"  - {user}@{host}: 密码错误")
        except socket.timeout:
            print(f"  - {user}@{host}: 连接超时")
        except Exception as e:
            print(f"  - {user}@{host}: {e}")
    
    return None, None


def run(ssh, cmd, timeout=30, silent=False):
    """Execute command on remote host, return stdout+stderr."""
    if not silent:
        print(f"  $ {cmd}")
    stdin, stdout, stderr = ssh.exec_command(cmd, timeout=timeout)
    out = stdout.read().decode(errors='replace')
    err = stderr.read().decode(errors='replace')
    if err and not silent:
        for line in err.strip().split('\n')[:5]:
            print(f"    err: {line}")
    return out.strip(), err.strip()


def upload(ssh, local_path, remote_path):
    """Upload a single file."""
    sftp = ssh.open_sftp()
    sftp.put(local_path, remote_path)
    sftp.close()


# ============================================================
# 主流程
# ============================================================
def deploy_target(target):
    print(f"\n{'='*55}")
    print(f"  {target['name']} ({target['host']})")
    print(f"{'='*55}")
    
    # 1. Connect
    print("[连接]")
    ssh, user = connect(target)
    if ssh is None:
        print(f"  ✗ 无法连接 {target['host']}")
        return False
    
    # 2. System info
    print("\n[系统信息]")
    out, _ = run(ssh, "uname -a")
    if out:
        print(f"  {out}")
    out, _ = run(ssh, "cat /proc/device-tree/model 2>/dev/null || echo N/A")
    if out:
        print(f"  Model: {out}")
    out, _ = run(ssh, "python3 --version 2>&1")
    print(f"  Python: {out}")
    
    # 3. Install deps
    print("\n[安装依赖]")
    run(ssh, "pip3 install numpy sounddevice 2>&1 | tail -3", timeout=60)
    
    # 4. Create directory and upload
    print("\n[上传代码]")
    run(ssh, f"mkdir -p {REMOTE_DIR}")
    
    for fname in ["config.py", "dsp.py", "audio_engine.py", "sec_path.py", "main.py", "requirements.txt"]:
        local_path = os.path.join(LOCAL_DIR, fname)
        remote_path = f"{REMOTE_DIR}/{fname}"
        try:
            upload(ssh, local_path, remote_path)
            print(f"  ✓ {fname}")
        except Exception as e:
            print(f"  ✗ {fname}: {e}")
    
    # 5. Import test
    print("\n[导入测试]")
    out, err = run(ssh, f"cd {REMOTE_DIR} && python3 -c \"from dsp import FxLMSFilter; import config; print('OK')\" 2>&1")
    if "OK" in out:
        print("  ✓ 模块导入正常")
    else:
        print(f"  ✗ 导入失败: {out} {err}")
    
    # 6. Audio devices
    print("\n[音频设备]")
    out, _ = run(ssh, f"cd {REMOTE_DIR} && python3 main.py devices 2>&1", timeout=15)
    for line in out.split('\n')[:20]:
        if line.strip():
            print(f"  {line}")
    
    # 7. ALSA cards
    print("\n[ALSA 声卡]")
    out, _ = run(ssh, "cat /proc/asound/cards 2>/dev/null || echo 'No ALSA'")
    for line in out.split('\n')[:10]:
        if line.strip():
            print(f"  {line}")
    
    # 8. Try ANC (only on Pi)
    if "raspberry" in target['name'].lower() or "pi" in target['name'].lower():
        print("\n[实时 ANC 测试 (3秒)]")
        print("  (需要 WM8960 HAT 插入)")
        out, err = run(ssh, f"cd {REMOTE_DIR} && timeout 8 python3 main.py run --duration 3 2>&1", timeout=15)
        for line in out.split('\n'):
            if line.strip():
                print(f"  {line}")
        if err:
            for line in err.split('\n')[:5]:
                print(f"  err: {line}")
    
    ssh.close()
    return True


# ============================================================
# Entry
# ============================================================
def main():
    print("=" * 55)
    print("  Python FxLMS ANC — 一键部署")
    print("=" * 55)
    print(f"  目标: {len(TARGETS)} 台机器")
    for t in TARGETS:
        print(f"    - {t['name']}: {t['host']}")
    print()
    
    results = {}
    for target in TARGETS:
        ok = deploy_target(target)
        results[target['name']] = ok
    
    # Summary
    print(f"\n{'='*55}")
    print("  部署汇总")
    print(f"{'='*55}")
    for name, ok in results.items():
        status = "✓ 成功" if ok else "✗ 失败"
        print(f"  {status}  {name}")
    print()

if __name__ == "__main__":
    main()
