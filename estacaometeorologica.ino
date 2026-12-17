#include <ESP8266WiFi.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BMP280.h>
#include <DHT.h>
#include <LittleFS.h>
#include "AdafruitIO_WiFi.h"

// Altitude local em metros (Boa Esperanca do Sul ~ 490m)
const float ALTITUDE_LOCAL = 488.0;

const char* VERSAO = "0.2.0";

// Credenciais lidas da caixa 3 (flash), nao ficam no codigo
String credUsuario, credChave, credRede, credSenha;
AdafruitIO_WiFi *io = nullptr;

// Feeds separados para cada sensor
AdafruitIO_Feed *feedTempDHT = nullptr;
AdafruitIO_Feed *feedTempBMP = nullptr;
AdafruitIO_Feed *feedUmid    = nullptr;
AdafruitIO_Feed *feedPres    = nullptr;
AdafruitIO_Feed *feedLuz     = nullptr;
AdafruitIO_Feed *feedLed     = nullptr;
AdafruitIO_Feed *feedOrvalho = nullptr;
AdafruitIO_Feed *feedVersao  = nullptr;

// Sensores
#define DHTPIN D6
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

Adafruit_BMP280 bmp;
bool bmpAtivo = false;
const int pinoLDR = A0;

unsigned long ultimoEnvio = 0;
const unsigned long intervaloEnvio = 15000; // 15 segundos

// Le as credenciais gravadas na caixa 3 pelo provisionador
bool carregarCredenciais() {
  if (!LittleFS.begin()) return false;
  File f = LittleFS.open("/credenciais.txt", "r");
  if (!f) return false;
  credUsuario = f.readStringUntil('\n'); credUsuario.trim();
  credChave   = f.readStringUntil('\n'); credChave.trim();
  credRede    = f.readStringUntil('\n'); credRede.trim();
  credSenha   = f.readStringUntil('\n'); credSenha.trim();
  f.close();
  return credUsuario.length() && credChave.length() && credRede.length();
}

// Funcao chamada quando voce aperta o botao no Adafruit IO
void controlarLedRemoto(AdafruitIO_Data *data) {
  String valor = data->toString();
  if (valor == "1" || valor == "ON") {
    digitalWrite(LED_BUILTIN, LOW);  // Liga LED interno
  } else {
    digitalWrite(LED_BUILTIN, HIGH); // Desliga LED interno
  }
}

float pontoOrvalho(float temp, float umidade) {
  float a = 17.625, b = 243.04;
  float gama = log(umidade / 100.0) + (a * temp) / (b + temp);
  return (b * gama) / (a - gama);
}

void setup() {
  Serial.begin(115200);

  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);

  dht.begin();

  Wire.begin(D2, D1);
  if (bmp.begin(0x76) || bmp.begin(0x77)) {
    bmpAtivo = true;
    Serial.println("BMP280 OK!");
  } else {
    Serial.println("Aviso: BMP280 nao encontrado.");
  }

  if (!carregarCredenciais()) {
    Serial.println("Sem credenciais na caixa 3!");
    while (true) {
      digitalWrite(LED_BUILTIN, LOW);  delay(200);
      digitalWrite(LED_BUILTIN, HIGH); delay(200);
    }
  }
  Serial.print("Credenciais lidas. Rede: ");
  Serial.println(credRede);

  io = new AdafruitIO_WiFi(credUsuario.c_str(), credChave.c_str(),
                           credRede.c_str(), credSenha.c_str());
  feedTempDHT = io->feed("temp-dht");
  feedTempBMP = io->feed("temp-bmp");
  feedUmid    = io->feed("umidade");
  feedPres    = io->feed("pressao");
  feedLuz     = io->feed("luminosidade");
  feedLed     = io->feed("led");
  feedOrvalho = io->feed("ponto-orvalho");
  feedVersao  = io->feed("versao");

  Serial.print("Conectando ao Adafruit IO");
  io->connect();
  feedLed->onMessage(controlarLedRemoto);

  bool estadoPisca = false;
  while (io->status() < AIO_CONNECTED) {
    estadoPisca = !estadoPisca;
    digitalWrite(LED_BUILTIN, estadoPisca ? LOW : HIGH);
    Serial.print(".");
    delay(250);
  }

  Serial.println("\nConectado!");

  digitalWrite(LED_BUILTIN, LOW);
  delay(5000);
  digitalWrite(LED_BUILTIN, HIGH);

  feedLed->get();
  feedVersao->save(VERSAO);
  Serial.print("Versao: "); Serial.println(VERSAO);
}

void loop() {
  io->run();

  if (millis() - ultimoEnvio >= intervaloEnvio) {
    ultimoEnvio = millis();

    float tempDHT = dht.readTemperature();
    float umidade = dht.readHumidity();

    if (!isnan(tempDHT)) {
      feedTempDHT->save(tempDHT);
      Serial.print("Temp DHT11: "); Serial.println(tempDHT);
    }

    if (!isnan(umidade)) {
      feedUmid->save(umidade);
      Serial.print("Umidade: "); Serial.println(umidade);
    }

    if (!isnan(tempDHT) && !isnan(umidade)) {
      float orvalho = pontoOrvalho(tempDHT, umidade);
      feedOrvalho->save(orvalho);
      Serial.print("Ponto de orvalho: "); Serial.println(orvalho);
    }

    if (bmpAtivo) {
      float tempBMP = bmp.readTemperature();
      float pressaoLocal = bmp.readPressure() / 100.0F;
      float pressaoNivelMar = bmp.seaLevelForAltitude(ALTITUDE_LOCAL, pressaoLocal);

      feedTempBMP->save(tempBMP);
      feedPres->save(pressaoNivelMar);

      Serial.print("Temp BMP280: "); Serial.println(tempBMP);
      Serial.print("Pressao Local: "); Serial.print(pressaoLocal); Serial.println(" hPa");
      Serial.print("Pressao Nivel do Mar: "); Serial.print(pressaoNivelMar); Serial.println(" hPa");
    }

    int leituraLDR = analogRead(pinoLDR);
    int luzPorcentagem = map(leituraLDR, 0, 1023, 0, 100);
    feedLuz->save(luzPorcentagem);
    Serial.print("Luz: "); Serial.print(luzPorcentagem); Serial.println("%");

    Serial.println("-------------------------");
  }
}