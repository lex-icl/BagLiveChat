#include <SPI.h>
#include <TFT_eSPI.h>
#include <LiquidCrystal_I2C.h>
#include "img.h"

TFT_eSPI tft = TFT_eSPI();
LiquidCrystal_I2C lcd(0x27, 16, 2);

void setup()
{
  Serial.begin(115200);
  tft.init();
  tft.setRotation(3);
  tft.setSwapBytes(true);
  tft.fillScreen(TFT_WHITE);
  delay(1000);
  tft.fillScreen(TFT_BLACK);
  delay(1000);
  tft.pushImage(0, 0, 320, 240, img.bin);
  lcd.init();
  lcd.begin(20, 4);
  lcd.backlight();
} 

void loop() 
{
  lcd.setCursor(3, 0);
  lcd.print("selamat pagi!!");
  delay(500);
  lcd.setCursor(3, 1);
  lcd.print("ah yuuko!...");
  delay(500);
  lcd.clear();
  heap_caps_get_largest_free_block(0);
}
