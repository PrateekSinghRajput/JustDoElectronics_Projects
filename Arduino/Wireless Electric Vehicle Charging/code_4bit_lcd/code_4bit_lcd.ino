#include <LiquidCrystal.h>

LiquidCrystal lcd(12, 11, 10, 9, 8, 7);

const int voltageSensorPin = A3; 

const float vRef = 5.0; 

const float voltageDividerRatio = 5.0; 

void setup() {
  lcd.begin(16, 2);
  
  lcd.setCursor(0, 0);
  lcd.print("Wireless EV");
  lcd.setCursor(0, 1);
  lcd.print("Charging System");
  
  delay(3000); 
  lcd.clear();
}

void loop() {
  int analogValue = analogRead(voltageSensorPin);
  
  float pinVoltage = (analogValue * vRef) / 1024.0;
  
  float actualVoltage = pinVoltage * voltageDividerRatio;
  
  if (actualVoltage < 0.1) {
    actualVoltage = 0.0;
  }

  lcd.setCursor(0, 0);
  lcd.print("Charging Volt:");
  
  lcd.setCursor(0, 1);
  lcd.print(actualVoltage, 2); 
  lcd.print(" V    ");         
  
  delay(500); 
}