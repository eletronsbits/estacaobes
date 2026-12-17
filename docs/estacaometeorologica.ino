#include <ESP8266WiFi.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BMP280.h>
#include <DHT.h>
#include <LittleFS.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266httpUpdate.h>
#include <WiFiClientSecure.h>
#include "AdafruitIO_WiFi.h"

const float ALTITUDE_LOCAL = 488.0;
const char* VERSAO = "0.3.4";

// Manifesto de atualizacao no GitHub publico
const char* URL_MANIFESTO =
  "https://raw.githubusercontent.com/eletronsbits/estacaobes/main/versao.json";

String credUsuario, credChave, credRede, credSenha;
AdafruitIO_WiFi *io = nullptr;

AdafruitIO_Feed *feedTempDHT = nullptr;
AdafruitIO_Feed *feedTempBMP = nullptr;
AdafruitIO_Feed *feedUmid    = nullptr;
AdafruitIO_Feed *feedPres    = nullptr;
AdafruitIO_Feed *feedLuz     = nullptr;
AdafruitIO_Feed *feedLed     = nullptr;
AdafruitIO_Feed *feedOrvalho = nullptr;
AdafruitIO_Feed *feedVersao  = nullptr;
AdafruitIO_Feed *feedAtualizar = nullptr;
AdafruitIO_Feed *feedStatusAtualizacao = nullptr;

#define DHTPIN D6
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

Adafruit_BMP280 bmp;
bool bmpAtivo = false;
const int pinoLDR = A0;

unsigned long ultimoEnvio = 0;
const unsigned long intervaloEnvio = 60000;

bool pedidoAtualizacao = false;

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

void controlarLedRemoto(AdafruitIO_Data *data) {
  String valor = data->toString();
  if (valor == "1" || valor == "ON") {
    digitalWrite(LED_BUILTIN, LOW);
  } else {
    digitalWrite(LED_BUILTIN, HIGH);
  }
}

// Botao de atualizacao: so anota o pedido, quem executa e o loop()
void comandoAtualizar(AdafruitIO_Data *data) {
  String valor = data->toString();
  if (valor == "1" || valor == "ON" || valor == "atualizar") {
    pedidoAtualizacao = true;
    Serial.println("Pedido de atualizacao recebido");
  }
}

float pontoOrvalho(float temp, float umidade) {
  float a = 17.625, b = 243.04;
  float gama = log(umidade / 100.0) + (a * temp) / (b + temp);
  return (b * gama) / (a - gama);
}

// Compara versoes numericamente: 1 se a > b, -1 se a < b, 0 se iguais
int compararVersoes(String a, String b) {
  int a1 = 0, a2 = 0, a3 = 0, b1 = 0, b2 = 0, b3 = 0;
  sscanf(a.c_str(), "%d.%d.%d", &a1, &a2, &a3);
  sscanf(b.c_str(), "%d.%d.%d", &b1, &b2, &b3);
  if (a1 != b1) return a1 > b1 ? 1 : -1;
  if (a2 != b2) return a2 > b2 ? 1 : -1;
  if (a3 != b3) return a3 > b3 ? 1 : -1;
  return 0;
}

// Extrai um campo de texto simples do JSON, sem biblioteca
String extrairJson(String json, String chave) {
  int i = json.indexOf("\"" + chave + "\"");
  if (i < 0) return "";
  i = json.indexOf(":", i);
  int inicio = json.indexOf("\"", i);
  int fim = json.indexOf("\"", inicio + 1);
  if (inicio < 0 || fim < 0) return "";
  return json.substring(inicio + 1, fim);
}

String hostDaUrl(String url) {
  String host = url;
  host.replace("https://", "");
  host.replace("http://", "");
  int barra = host.indexOf("/");
  if (barra >= 0) host = host.substring(0, barra);
  return host;
}

void prepararClienteSeguro(WiFiClientSecure &cliente, String url) {
  cliente.setInsecure();
  String host = hostDaUrl(url);
  bool mfln = cliente.probeMaxFragmentLength(host.c_str(), 443, 512);
  cliente.setBufferSizes(mfln ? 512 : 1024, 1024);
  Serial.print("MFLN ");
  Serial.print(host);
  Serial.print(": ");
  Serial.println(mfln ? "sim" : "nao");
  Serial.print("Heap livre: ");
  Serial.println(ESP.getFreeHeap());
}

bool baixarManifesto(String &versaoNova, String &urlFirmware) {
  WiFiClientSecure cliente;
  prepararClienteSeguro(cliente, URL_MANIFESTO);
  HTTPClient http;
  http.setTimeout(15000);
  http.begin(cliente, URL_MANIFESTO);
  int codigo = http.GET();
  if (codigo != 200) {
    Serial.print("Erro ao buscar manifesto: ");
    Serial.println(codigo);
    http.end();
    return false;
  }
  String manifesto = http.getString();
  http.end();
  versaoNova = extrairJson(manifesto, "versao");
  urlFirmware = extrairJson(manifesto, "url");
  Serial.println("Manifesto: versao " + versaoNova);
  return versaoNova != "" && urlFirmware != "";
}

// Roda logo no boot, antes de conectar ao Adafruit IO.
// Assim o download usa a memoria toda, sem outra conexao TLS disputando.
void atualizarNoBootSePedido() {
  if (!LittleFS.exists("/atualizar.flag")) return;
  LittleFS.remove("/atualizar.flag");

  Serial.println("Pedido de atualizacao encontrado. Conectando ao Wi-Fi...");
  WiFi.mode(WIFI_STA);
  WiFi.begin(credRede.c_str(), credSenha.c_str());
  unsigned long inicio = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 30000) {
    delay(250);
    Serial.print(".");
  }
  Serial.println();
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("Wi-Fi nao conectou para atualizar.");
    return;
  }

  String versaoNova, urlFirmware;
  if (!baixarManifesto(versaoNova, urlFirmware)) return;
  if (compararVersoes(versaoNova, VERSAO) <= 0) {
    Serial.println("Ja esta na versao mais nova: " + String(VERSAO));
    return;
  }

  for (int tentativa = 1; tentativa <= 3; tentativa++) {
    Serial.print("Baixando firmware ");
    Serial.print(versaoNova);
    Serial.print(", tentativa ");
    Serial.println(tentativa);

    WiFiClientSecure clienteUpdate;
    prepararClienteSeguro(clienteUpdate, urlFirmware);

    HTTPClient http;
    http.setTimeout(30000);
    http.useHTTP10(true);
    http.begin(clienteUpdate, urlFirmware);
    int codigo = http.GET();
    if (codigo != 200) {
      Serial.print("Erro HTTP no firmware: ");
      Serial.println(codigo);
      http.end();
      delay(3000);
      continue;
    }

    int tamanho = http.getSize();
    Serial.print("Tamanho do firmware: ");
    Serial.println(tamanho);
    if (tamanho <= 0 || !Update.begin(tamanho)) {
      Serial.println("Nao coube na memoria de atualizacao.");
      http.end();
      delay(3000);
      continue;
    }

    WiFiClient &fluxo = http.getStream();
    size_t gravado = 0;
    uint8_t buffer[1024];
    unsigned long ultimoDado = millis();
    while (gravado < (size_t)tamanho && millis() - ultimoDado < 30000) {
      size_t disponivel = fluxo.available();
      if (disponivel == 0) {
        delay(10);
        continue;
      }
      size_t ler = min(disponivel, sizeof(buffer));
      ler = min(ler, (size_t)tamanho - gravado);
      size_t lido = fluxo.read(buffer, ler);
      if (lido == 0) continue;
      if (Update.write(buffer, lido) != lido) break;
      gravado += lido;
      ultimoDado = millis();
    }
    Serial.print("Gravado: ");
    Serial.println(gravado);
    http.end();

    if (gravado == (size_t)tamanho && Update.end(true)) {
      Serial.println("Atualizacao instalada. Reiniciando...");
      delay(1000);
      ESP.restart();
    }
    Serial.print("Falha ao gravar. Erro: ");
    Serial.println(Update.getError());
    delay(3000);
  }
  Serial.println("Atualizacao falhou. Voltando a operacao normal.");
}

// Botao do Adafruit: anota o pedido na flash e reinicia.
// Quem baixa de verdade e atualizarNoBootSePedido(), sem o Adafruit no caminho.
void verificarAtualizacao() {
  feedStatusAtualizacao->save("Reiniciando para atualizar...");
  io->run();
  delay(1000);
  File f = LittleFS.open("/atualizar.flag", "w");
  if (f) {
    f.print("1");
    f.close();
  }
  ESP.restart();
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

  atualizarNoBootSePedido();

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
  feedAtualizar = io->feed("atualizar");
  // Status usa o mesmo feed da versao (limite de feeds do plano gratuito)
  feedStatusAtualizacao = io->feed("versao");

  Serial.print("Conectando ao Adafruit IO");
  io->connect();
  feedLed->onMessage(controlarLedRemoto);
  feedAtualizar->onMessage(comandoAtualizar);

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
  feedVersao->save(String(VERSAO));
  Serial.print("Versao: "); Serial.println(VERSAO);
}

void loop() {
  io->run();

  if (pedidoAtualizacao) {
    pedidoAtualizacao = false;
    verificarAtualizacao();
  }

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