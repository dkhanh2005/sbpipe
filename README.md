# SBPIPE – Linux Character Device Driver

Driver thiết bị ký tự sử dụng ring buffer, hỗ trợ nhiều reader/writer đồng thời, blocking/non-blocking I/O, poll và ghi nguyên tử tối đa 64 byte.

## Cấu trúc project

| File / Thư mục | Mô tả |
|---|---|
| sbpipe.c | Mã nguồn driver |
| Makefile | Biên dịch driver |
| tests/ | 5 chương trình kiểm thử bằng C |
| run_tests.sh | Script kiểm thử tự động |
| logs/ | Kết quả kiểm thử và log kernel |

## 1. Môi trường kiểm thử

- Host: Ubuntu 22.04.5 LTS, kernel 6.8.0-138-generic,
  x86_64, 16 CPU logic.
- QEMU: Linux 5.15.163-edu, x86_64, 2 vCPU.
- Kernel source: ~/linux-5.15.163.
- Biên dịch trên Host, nạp module và kiểm thử trong QEMU.

## 2. Biên dịch trên Host

```bash
make
make test
```

## 3. Copy sang QEMU

```bash
scp -P 2222 sbpipe.ko run_tests.sh student@localhost:~/sbpipe/
scp -P 2222 -r tests student@localhost:~/sbpipe/
```

## Nạp và kiểm tra module thủ công

Thực hiện trong QEMU:

```bash
sudo insmod sbpipe.ko capacity=128
ls -l /dev/sbpipe*
echo "hello" | sudo tee /dev/sbpipe0
sudo cat /dev/sbpipe0
sudo rmmod sbpipe
```

## 4. Chạy kiểm thử trong QEMU

```bash
cd ~/sbpipe
chmod +x run_tests.sh
sudo ./run_tests.sh
```

Script tự động nạp module, chạy toàn bộ test, gỡ module và kiểm tra log kernel.

Kết quả thành công:

```text
=== ALL TESTS PASSED ===
```

Mã thoát: `0`.

## 5. Dọn dẹp file biên dịch

```bash
make clean
```

