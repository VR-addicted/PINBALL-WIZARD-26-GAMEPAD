import serial
import time

ser = serial.Serial("COM7", 115200, timeout=1)
ser.write(b"\r\n")
time.sleep(0.5)
lines = []
t0 = time.time()
while time.time() - t0 < 3.0:
    line = ser.readline()
    if line:
        lines.append(line.decode("utf-8", errors="replace").strip())
ser.close()
print("Lines read:", len(lines))
for l in lines:
    print(l)
