#include <Wire.h>
#include <LiquidCrystal_I2C.h> // 若為16針直連請換成 #include <LiquidCrystal.h>
#include <math.h>

/* --- 硬體腳位定義 --- */
#define NTC_PIN A0        // 水冷熱端溫度感測
#define TEC_PWM_PIN 9     // 製冷片 MOSFET (D9)
#define FAN_PWM_PIN 10    // 風扇 MOSFET (D10)
#define RELAY_PIN 4       // 繼電器控制 (切換至手動旋鈕)
#define SW_STANDBY_PIN 2  // 船型開關 待機位 (模式 O)
#define SW_AUTO_PIN 3     // 船型開關 自動位 (模式 II)
// 模式 I (手動) 視為兩個開關皆未觸發 (Floating/High)

/* --- 功率參數設定 (0-255) --- */
// 檔位定義：0:關閉, 1:MIN, 2:ECO, 3:STD, 4:PRO, 5:MAX
const int FAN_LEVELS[] = {0, 80, 140, 190, 230, 255}; // 5檔全速 100%
const int TEC_LEVELS[] = {0, 70, 130, 180, 220, 240}; // 5檔安全鎖定約 94%，避免焦耳熱反抽
const char* LEVEL_NAMES[] = {"OFF", "MIN", "ECO", "STD", "PRO", "MAX"};

/* --- 系統變數 --- */
float currentTemp = 0;
float lastTemp = 0;
float tempSlope = 0;      // 溫度變化率 dT/dt
int fanLvl = 3;           // 初始風扇檔位
int tecLvl = 3;           // 初始製冷檔位
unsigned long lastUpdate = 0;
unsigned long lastTrendCheck = 0;
unsigned long modeSwitchTime = 0;

int displayPage = 0;      // 0:模式檔位, 1:實體輸出, 2:溫度資訊
unsigned long lastPageFlip = 0;
const int PAGE_INTERVAL = 3000; // 每3秒切換一次頁面

// LCD 實體 (請根據你的LCD位址修改 0x27 或 0x3F)
LiquidCrystal_I2C lcd(0x27, 16, 2); 

void setup() {
  Serial.begin(115200);
  
  pinMode(TEC_PWM_PIN, OUTPUT);
  pinMode(FAN_PWM_PIN, OUTPUT);
  pinMode(RELAY_PIN, OUTPUT);
  pinMode(SW_STANDBY_PIN, INPUT_PULLUP);
  pinMode(SW_AUTO_PIN, INPUT_PULLUP);

  lcd.init();
  lcd.backlight();
  lcd.print("WARRIOR SYSTEM");
  delay(1500);
  lcd.clear();
}

void loop() {
  unsigned long now = millis();
  
  // 1. 讀取與計算溫度趨勢 (每2秒計算一次斜率)
  currentTemp = readTemperature();
  if (now - lastTrendCheck >= 2000) {
    tempSlope = (currentTemp - lastTemp); // 簡單的 dT
    lastTemp = currentTemp;
    lastTrendCheck = now;
  }

  // 2. 模式判斷邏輯
  if (digitalRead(SW_STANDBY_PIN) == LOW) {
    runStandbyMode();
  } 
  else if (digitalRead(SW_AUTO_PIN) == LOW) {
    runAutoMode(now);
  } 
  else {
    runManualMode();
  }

  // 3. LCD 跑馬燈分頁顯示
  handleDisplay(now);
}

/* --- 模式執行函數 --- */

void runStandbyMode() {
  digitalWrite(RELAY_PIN, LOW); // 繼電器關閉，使用Arduino控制
  fanLvl = 3;
  tecLvl = 3;
  analogWrite(FAN_PWM_PIN, FAN_LEVELS[fanLvl]);
  analogWrite(TEC_PWM_PIN, TEC_LEVELS[tecLvl]);
}

void runManualMode() {
  // 手動模式：關閉所有Arduino輸出，繼電器切換至外部PWM旋鈕
  digitalWrite(RELAY_PIN, HIGH); 
  analogWrite(FAN_PWM_PIN, 0);
  analogWrite(TEC_PWM_PIN, 0);
  fanLvl = 0;
  tecLvl = 0;
}

void runAutoMode(unsigned long now) {
  digitalWrite(RELAY_PIN, LOW);
  
  // 根據觀察週期進行邏輯判定
  if (now - lastUpdate >= 15000) { // 取平均觀察週期 15s
    // 升壓邏輯 (風扇先行)
    if (tempSlope > 0.2) { // 升溫中
      if (fanLvl < 5) fanLvl++;
      else if (tecLvl < 5) tecLvl++;
    } 
    // 降壓邏輯 (製冷先降)
    else if (tempSlope < -0.3 || currentTemp < 22.0) { // 降溫中或已足夠冷
      if (tecLvl > 1) tecLvl--;
      else if (fanLvl > 1) fanLvl--;
    }
    
    // 安全鎖定
    if (currentTemp > 60.0) { fanLvl = 3; tecLvl = 3; }
    
    lastUpdate = now;
  }
  
  analogWrite(FAN_PWM_PIN, FAN_LEVELS[fanLvl]);
  analogWrite(TEC_PWM_PIN, TEC_LEVELS[tecLvl]);
}

/* --- 溫度讀取 (包含iPad M4熱負荷補償計算) --- */
float readTemperature() {
  int raw = analogRead(NTC_PIN);
  float res = 1000.0 / ((1023.0 / (float)raw) - 1.0);
  float temp = log(res / 10000.0) / 3950.0 + 1.0 / (25.0 + 273.15);
  temp = (1.0 / temp) - 273.15;
  
  // 模擬 iPad M4 滿血版負載下的熱端偏移補償
  // 在高功率(TEC Lvl 4/5)時，假設熱端因 M4 產熱額外增加 5 度
  if (tecLvl >= 4) return temp + 5.0; 
  return temp;
}

/* --- LCD 顯示系統 --- */
void handleDisplay(unsigned long now) {
  if (now - lastPageFlip >= PAGE_INTERVAL) {
    displayPage = (displayPage + 1) % 3;
    lastPageFlip = now;
    lcd.clear();
  }

  // 取得當前顯示檔位名稱 (取風扇與製冷中較高者)
  int displayLvl = (fanLvl >= tecLvl) ? fanLvl : tecLvl;
  if (digitalRead(SW_STANDBY_PIN) == LOW) displayLvl = 3; // 待機固定顯示 STD

  lcd.setCursor(0, 0);
  switch (displayPage) {
    case 0: // LCD第一頁：模式名稱
      lcd.print("MODE:");
      if (digitalRead(SW_STANDBY_PIN) == LOW) lcd.print(" STANDBY");
      else if (digitalRead(SW_AUTO_PIN) == LOW) {
        lcd.print(" AUTO_");
        lcd.print(LEVEL_NAMES[displayLvl]);
      } else lcd.print(" MANUAL");
      
      lcd.setCursor(0, 1);
      lcd.print("SYSTEM READY >>"); // 簡單跑馬燈效果提示
      break;

    case 1: // LCD第二頁：實體檔位狀態
      lcd.print("Pwr Status:");
      lcd.setCursor(0, 1);
      lcd.print("F:"); lcd.print(fanLvl);
      lcd.print("  T:"); lcd.print(tecLvl);
      lcd.print("  ["); lcd.print(LEVEL_NAMES[displayLvl]); lcd.print("]");
      break;

    case 2: // LCD第三頁：溫度資訊
      lcd.print("Temp Monitor:");
      lcd.setCursor(0, 1);
      lcd.print("TEC_H: "); 
      lcd.print(currentTemp, 1);
      lcd.print((char)223); lcd.print("C"); // 顯示度數符號
      break;
  }
}