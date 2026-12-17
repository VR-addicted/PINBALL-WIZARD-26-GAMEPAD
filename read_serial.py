import serial, time
try:
    s = serial.Serial('COM7', 115200, timeout=1)
    time.sleep(3)
    data = s.read(s.in_waiting)
    print("READ BYTES:", len(data))
    print(data.decode('utf-8', 'ignore'))
    s.close()
except Exception as e:
    print("Error:", e)
