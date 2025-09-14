# Building

```bash
# Requires liburing-dev headers
# sudo apt install liburing-dev
gcc -o mnemosyne mnemosyne.c -luring


# Copy from ramdisk to network storage
./mnemosyne /mnt/ramdisk/large_file.dat /mnt/network/large_file.dat

# Copy from SSD to network storage
./mnemosyne /mnt/ssd/large_file.dat /mnt/network/large_file.dat

# Copy between any two files
./mnemosyne input.txt output.txt
```