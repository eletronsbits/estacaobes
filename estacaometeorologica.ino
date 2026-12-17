#include <ESP8266WiFi.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BMP280.h>
#include <DHT.h>
#include "AdafruitIO_WiFi.h"
#include "config.h"
// Altitude local em metros (Boa Esperança do Sul ~ 490m)
const float ALTITUDE_LOCAL = 488.0;

const char* VERSAO = "0.1.0";


AdafruitIO_WiFi io(IO_USERNAME, IO_KEY, WIFI_SSID, WIFI_PASSWORD);

// Feeds separados para cada sensor
AdafruitIO_Feed *feedTempDHT = io.feed("temp-dht");
AdafruitIO_Feed *feedTempBMP = io.feed("temp-bmp");
AdafruitIO_Feed *feedUmid    = io.feed("umidade");
AdafruitIO_Feed *feedPres    = io.feed("pressao");
AdafruitIO_Feed *feedLuz     = io.feed("luminosidade");
AdafruitIO_Feed *feedLed     = io.feed("led");
AdafruitIO_Feed *feedOrvalho = io.feed("ponto-orvalho");
AdafruitIO_Feed *feedVersao  = io.feed("versao");

// Sensores
#define DHTPIN D6
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

Adafruit_BMP280 bmp;
bool bmpAtivo = false;
const int pinoLDR = A0;

unsigned long ultimoEnvio = 0;
const unsigned long intervaloEnvio = 15000; // 15 segundos (20 envios/min)

// Função chamada quando você aperta o botão no Adafruit IO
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

  // Configura o LED interno (Lógica invertida: LOW = aceso, HIGH = apagado)
  pinMode(LED_BUILTIN, OUTPUT);
  digitalWrite(LED_BUILTIN, HIGH);

  dht.begin();

  // Inicia I2C nos pinos D2 (SDA) e D1 (SCL)
  Wire.begin(D2, D1);
  if (bmp.begin(0x76) || bmp.begin(0x77)) {
    bmpAtivo = true;
    Serial.println("BMP280 OK!");
  } else {
    Serial.println("Aviso: BMP280 nao encontrado.");
  }

  Serial.print("Conectando ao Adafruit IO");
  io.connect();
  feedLed->onMessage(controlarLedRemoto);

  // 1. Pisca o LED enquanto está tentando conectar
  bool estadoPisca = false;
  while (io.status() < AIO_CONNECTED) {
    estadoPisca = !estadoPisca;
    digitalWrite(LED_BUILTIN, estadoPisca ? LOW : HIGH);
    Serial.print(".");
    delay(250); // Velocidade da piscada
  }

  Serial.println("\nConectado!");

  // 2. Conectou com sucesso! Fica aceso contínuo por 5 segundos
  digitalWrite(LED_BUILTIN, LOW); // Acende
  delay(5000);                    // Aguarda 5 segundos
  digitalWrite(LED_BUILTIN, HIGH); // Apaga

  // 3. Libera o controle normal para o botão remoto
  feedLed->get();
  feedVersao->save(VERSAO);
Serial.print("Versao: "); Serial.println(VERSAO);
}

void loop() {
  io.run();

  if (millis() - ultimoEnvio >= intervaloEnvio) {
    ultimoEnvio = millis();

    // 1. Leitura e envio do DHT11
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

    // 2. Leitura e envio do BMP280
    if (bmpAtivo) {
      float tempBMP = bmp.readTemperature();
      float pressaoLocal = bmp.readPressure() / 100.0F;
      
      // Converte a pressão local para o nível do mar usando a biblioteca da Adafruit
      float pressaoNivelMar = bmp.seaLevelForAltitude(ALTITUDE_LOCAL, pressaoLocal);

      feedTempBMP->save(tempBMP);
      feedPres->save(pressaoNivelMar); // Envia a pressão já convertida para o feed
      
      Serial.print("Temp BMP280: "); Serial.println(tempBMP);
      Serial.print("Pressao Local: "); Serial.print(pressaoLocal); Serial.println(" hPa");
      Serial.print("Pressao Nivel do Mar: "); Serial.print(pressaoNivelMar); Serial.println(" hPa");
    }

    // 3. Leitura e envio do LDR
    int leituraLDR = analogRead(pinoLDR);
    int luzPorcentagem = map(leituraLDR, 0, 1023, 0, 100);
    feedLuz->save(luzPorcentagem);
    Serial.print("Luz: "); Serial.print(luzPorcentagem); Serial.println("%");
    
    Serial.println("-------------------------");
  }
}
