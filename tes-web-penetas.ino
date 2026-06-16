#include <WiFi.h>
#include <FirebaseESP32.h>
#include <Wire.h>
#include <LiquidCrystal_I2C.h>
#include "DHT.h"
#include <ESP32Servo.h>
#include <SPI.h>
#include <SD.h>
#include "time.h"

// --- KONFIGURASI WIFI & FIREBASE ---
#define WIFI_SSID "polban-2.4G-ext"
#define WIFI_PASSWORD "12polban34"
#define FIREBASE_HOST "smart-egg-incubator-d22d3-default-rtdb.asia-southeast1.firebasedatabase.app"
#define FIREBASE_AUTH "d3DjzpAeLcMfV02hVkA8g8XpSFLssxeYNeyMOqf1"

// --- KONFIGURASI NTP & TIMEZONE ---
const char* ntpServer = "pool.ntp.org";
const long gmtOffset_sec = 25200; // GMT+7 WIB
const int daylightOffset_sec = 0;

// --- KONFIGURASI PIN ---
#define DHTPIN 4
#define DHTTYPE DHT22
#define RELAY_LAMP 25
#define RELAY_FAN  26
#define SERVO_PIN 27
#define MQ2_PIN    34
#define MQ135_PIN  35
#define SD_CS 5

// --- NAMA FILE ---
const char* csvFileName = "/Data_logger_penetas_Telur.csv";
const char* txtFileName = "/Data_logger_penetas_Telur.txt";

// --- INSTANCE ---
DHT dht(DHTPIN, DHTTYPE);
LiquidCrystal_I2C lcd(0x27, 20, 4);
Servo trayServo;
FirebaseData fbdo;
FirebaseData fbdoConfig;
FirebaseAuth auth;
FirebaseConfig config;

// --- VARIABEL GLOBAL ---
unsigned long prevSd = 0, prevServo = 0, prevFb = 0, prevLcd = 0;
long sdInterval = 10000; 
unsigned long servoInterval = 21600000; // 6 Jam dalam milidetik

bool lampStatus = false, fanStatus = false, isSD = false;
String mqStatus = "OK";
String servoPosName = "LURUS";
int currentServoAngle = 90; 
int sdCounter = 0; 

// Fungsi mendapatkan struktur Hari, Tanggal/Bulan/Tahun Waktu Lengkap
String getFullRealTime() {
  struct tm timeinfo;
  if(!getLocalTime(&timeinfo)) return "NTP_ERR";
  
  char fullStringBuff[40];
  const char* days[] = {"Minggu", "Senin", "Selasa", "Rabu", "Kamis", "Jumat", "Sabtu"};
  
  // Format Hasil: Hari, DD/MM/YYYY HH:MM:SS
  sprintf(fullStringBuff, "%s, %02d/%02d/%04d %02d:%02d:%02d", 
          days[timeinfo.tm_wday], 
          timeinfo.tm_mday, 
          timeinfo.tm_mon + 1, 
          timeinfo.tm_year + 1900, 
          timeinfo.tm_hour, 
          timeinfo.tm_min, 
          timeinfo.tm_sec);
          
  return String(fullStringBuff);
}

void moveServoSmooth(int targetAngle, int speedDelay) {
  if (currentServoAngle < targetAngle) {
    for (int pos = currentServoAngle; pos <= targetAngle; pos++) {
      trayServo.write(pos);
      delay(speedDelay); 
    }
  } else {
    for (int pos = currentServoAngle; pos >= targetAngle; pos--) {
      trayServo.write(pos);
      delay(speedDelay);
    }
  }
  currentServoAngle = targetAngle; 
}

void setup() {
  Serial.begin(115200);
  lcd.init();
  lcd.backlight();
  lcd.setCursor(0, 0); lcd.print("   EGG INCUBATOR    ");
  lcd.setCursor(0, 1); lcd.print("  SYSTEM UPDATING.. ");

  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) { delay(500); }

  // Sinkronisasi Waktu NTP
  configTime(gmtOffset_sec, daylightOffset_sec, ntpServer);
  
  config.host = FIREBASE_HOST;
  config.signer.tokens.legacy_token = FIREBASE_AUTH;
  Firebase.begin(&config, &auth);
  Firebase.reconnectWiFi(true);
  
  dht.begin();
  pinMode(RELAY_LAMP, OUTPUT); 
  pinMode(RELAY_FAN, OUTPUT);
  
  // Inisialisasi awal (Lampu Nyala)
  digitalWrite(RELAY_LAMP, LOW); lampStatus = true; 
  digitalWrite(RELAY_FAN, HIGH); fanStatus = false;  
  
  trayServo.attach(SERVO_PIN); 
  trayServo.write(90); 

  if (SD.begin(SD_CS)) {
    isSD = true;
    if (!SD.exists(csvFileName)) {
      File csvFile = SD.open(csvFileName, FILE_WRITE);
      if (csvFile) { 
        // Mengubah Header CSV agar sesuai kolom Tanggal Waktu baru
        csvFile.println("No.,Hari Tanggal Waktu,Temp,Hum,MQ2,MQ135,Lamp,Fan,Tray,Status"); 
        csvFile.close(); 
      }
    }
  }
  lcd.clear();
}

void loop() {
  float suhu = dht.readTemperature();
  float hum = dht.readHumidity();
  int mq2Value = analogRead(MQ2_PIN);
  int mq135Value = analogRead(MQ135_PIN);

  // --- LOGIKA KONTROL LAMPU (SUHU 37-39) ---
  if (suhu >= 39.0) { 
    digitalWrite(RELAY_LAMP, HIGH); // MATI
    lampStatus = false;
  } else if (suhu <= 37.0) { 
    digitalWrite(RELAY_LAMP, LOW);  // NYALA
    lampStatus = true;
  }

  // --- LOGIKA KONTROL KIPAS (HUMIDITY 80%) ---
  if (hum > 80.0) {
    digitalWrite(RELAY_FAN, LOW);  // NYALA
    fanStatus = true;
  } else {
    digitalWrite(RELAY_FAN, HIGH); // MATI
    fanStatus = false;
  }
  
  if (mq2Value > 700) mqStatus = "SMOKE!";
  else if (mq135Value > 2500) mqStatus = "GAS!!";
  else mqStatus = "SAFE ";

  unsigned long currentMillis = millis();

  // 1. Sinkronisasi Interval SD
  if (currentMillis - prevFb >= 5000) {
    Firebase.getInt(fbdoConfig, "/config/sd_interval");
    if(fbdoConfig.intData() > 0) sdInterval = fbdoConfig.intData();
  }

  // 2. Siklus Gerakan Servo (Setiap 6 JAM)
  if (currentMillis - prevServo >= servoInterval) {
    prevServo = currentMillis;
    static int step = 0;
    if (step == 0) { moveServoSmooth(60, 30); servoPosName = "KIRI  "; step = 1; }
    else if (step == 1) { moveServoSmooth(90, 30); servoPosName = "LURUS "; step = 2; }
    else if (step == 2) { moveServoSmooth(120, 30); servoPosName = "KANAN "; step = 3; }
    else { moveServoSmooth(90, 30); servoPosName = "LURUS "; step = 0; }
  }

  // 3. Simpan Data ke SD Card (Format Diperbarui Hari, Tanggal/Bulan/Tahun)
  if (isSD && (currentMillis - prevSd >= sdInterval)) {
    prevSd = currentMillis;
    sdCounter++; 
    String currentFullTime = getFullRealTime();

    File f_csv = SD.open(csvFileName, FILE_APPEND);
    if (f_csv) {
      f_csv.print(sdCounter); f_csv.print(",");
      f_csv.print(currentFullTime); f_csv.print(","); // Format Tanggal Lengkap tertulis ke CSV
      f_csv.print(suhu, 1); f_csv.print(",");
      f_csv.print(hum, 1); f_csv.print(",");
      f_csv.print(mq2Value); f_csv.print(",");
      f_csv.print(mq135Value); f_csv.print(",");
      f_csv.print(lampStatus ? "ON," : "OFF,");
      f_csv.print(fanStatus ? "ON," : "OFF,");
      f_csv.print(servoPosName + ",");
      f_csv.println(mqStatus);
      f_csv.close();
    }

    File f_txt = SD.open(txtFileName, FILE_APPEND);
    if (f_txt) {
      char buffer[150];
      // Memperlebar buffer text logger untuk menampung teks tanggal yang lebih panjang
      sprintf(buffer, "%03d | %22s | %2.1f | %2.1f | %4d | %5d | %3s | %3s | %5s | %s", 
              sdCounter, currentFullTime.c_str(), suhu, hum, mq2Value, mq135Value, 
              (lampStatus ? "ON " : "OFF"), (fanStatus ? "ON " : "OFF"), 
              servoPosName.c_str(), mqStatus.c_str());
      f_txt.println(buffer);
      f_txt.close();
    }
    Firebase.setString(fbdo, "/monitoring/sd_last_sync", currentFullTime);
  }

  // 4. Update Firebase
  if (currentMillis - prevFb >= 3000) {
    prevFb = currentMillis;
    FirebaseJson json;
    json.set("temp", suhu); json.set("hum", hum);
    json.set("mq2", mq2Value); json.set("mq135", mq135Value);
    json.set("lamp", lampStatus ? "ON" : "OFF");
    json.set("fan", fanStatus ? "ON" : "OFF");
    json.set("servo", servoPosName);
    json.set("status", mqStatus);
    json.set("sd_status", isSD ? "OK" : "ERR");
    Firebase.setJSON(fbdo, "/monitoring", json);
  }

  // 5. LCD Update (Hanya mengambil potongan Waktu Jam:Menit:Detik agar pas di baris LCD)
  if (currentMillis - prevLcd >= 1000) {
    prevLcd = currentMillis;
    struct tm timeinfo;
    char timeOnly[10] = "--:--:--";
    if(getLocalTime(&timeinfo)) {
      strftime(timeOnly, sizeof(timeOnly), "%H:%M:%S", &timeinfo);
    }

    lcd.setCursor(0, 0);
    lcd.print("JAM: "); lcd.print(timeOnly);
    lcd.setCursor(0, 1);
    lcd.print("T:"); lcd.print(suhu, 1); lcd.print("C H:"); lcd.print(hum, 1); lcd.print("%");
    lcd.setCursor(0, 2);
    lcd.print("L:"); lcd.print(lampStatus ? "ON " : "OFF");
    lcd.print(" F:"); lcd.print(fanStatus ? "ON " : "OFF");
    lcd.setCursor(11, 2);
    lcd.print("S:"); lcd.print(servoPosName);
    lcd.setCursor(0, 3);
    lcd.print("ST:"); lcd.print(mqStatus);
    lcd.setCursor(11, 3);
    lcd.print("SD:"); lcd.print(isSD ? "OK" : "ERR");
  }
}