"""Бекенд погоди: Open-Meteo -> MQTT (weather_tama_44/weather)."""
import json
import time
import urllib.request

import paho.mqtt.client as mqtt

CITY = "Lviv"
LATITUDE = 49.8397
LONGITUDE = 24.0297

BROKER = "broker.hivemq.com"
PORT = 1883
TOPIC = "weather_tama_44/weather"

INTERVAL = 10 * 60  # секунд між оновленнями
RETRY = 60          # пауза після помилки

API_URL = (
    "https://api.open-meteo.com/v1/forecast"
    f"?latitude={LATITUDE}&longitude={LONGITUDE}"
    "&current=temperature_2m,weather_code"
)


def normalize(code):
    """Код погоди WMO -> один із 4 типів, які розуміє прошивка."""
    if code in (0, 1):
        return "sun"
    if code in (71, 73, 75, 77, 85, 86):
        return "snow"
    if 51 <= code <= 67 or 80 <= code <= 82 or 95 <= code <= 99:
        return "rain"
    return "clouds"  # 2, 3 (хмарно), 45, 48 (туман) та невідомі коди


def fetch_weather():
    """Повертає рядок формату 'тип,температура', напр. 'rain,9'."""
    with urllib.request.urlopen(API_URL, timeout=15) as response:
        current = json.load(response)["current"]
    return f"{normalize(current['weather_code'])},{round(current['temperature_2m'])}"


def on_connect(client, userdata, flags, reason_code, properties):
    print(f"MQTT: {reason_code}")


def main():
    client = mqtt.Client(mqtt.CallbackAPIVersion.VERSION2)
    client.on_connect = on_connect
    client.connect_async(BROKER, PORT)
    client.loop_start()  # мережа та перепідключення у фоновому потоці

    print(f"Бот погоди для міста {CITY}. Зупинка: Ctrl+C")
    try:
        while True:
            delay = RETRY
            try:
                payload = fetch_weather()
                if client.is_connected():
                    # retain: пристрій отримає останню погоду одразу після ввімкнення
                    info = client.publish(TOPIC, payload, qos=1, retain=True)
                    info.wait_for_publish(timeout=10)
                    if info.is_published():
                        print(f"{time.strftime('%H:%M:%S')} надіслано: {payload}")
                        delay = INTERVAL
                    else:
                        print("Брокер не підтвердив повідомлення")
                else:
                    print("Ще немає з'єднання з брокером")
                    delay = 5
            except Exception as error:
                print(f"Помилка: {error}")
            time.sleep(delay)
    except KeyboardInterrupt:
        print("Зупинено")
    finally:
        client.loop_stop()
        client.disconnect()


if __name__ == "__main__":
    main()
