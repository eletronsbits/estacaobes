// Estacao Meteorologica BES - versao 0.4.3
// Firebase no lugar do Adafruit IO. Credenciais na caixa 3 (LittleFS).
// Parte de atualizacao preservada da 0.3.5 provada.
// Novidade: devolve o numero do ultimo comando executado.

#include <ESP8266WiFi.h>
#include <Wire.h>
#include <Adafruit_Sensor.h>
#include <Adafruit_BMP280.h>
#include <DHT.h>
#include <LittleFS.h>
#include <ESP8266HTTPClient.h>
#include <ESP8266httpUpdate.h>
#include <WiFiClientSecure.h>
#include <time.h>

const float ALTITUDE_LOCAL = 488.0;
const char* VERSAO = "0.4.3";

// Manifesto de atualizacao no GitHub publico
const char* URL_MANIFESTO =
  "https://raw.githubusercontent.com/eletronsbits/estacaobes/main/versao.json";
const char* FIREBASE_HOST = "estacaobes-default-rtdb.firebaseio.com";

String credRede, credSenha, credApiKey, credEmail, credSenhaEsp;
String idToken;
unsigned long tokenExpiraEm = 0;

#define DHTPIN D6
#define DHTTYPE DHT11
DHT dht(DHTPIN, DHTTYPE);

Adafruit_BMP280 bmp;
bool bmpAtivo = false;
const int pinoLDR = A0;

unsigned long ultimoEnvio = 0;
unsigned long ultimoHistorico = 0;
unsigned long ultimaConsultaComando = 0;
long ultimoComandoExecutado = 0;
const unsigned long intervaloEnvio = 15000;
const unsigned long intervaloHistorico = 60000;
const unsigned long intervaloComando = 60000;

bool carregarCredenciais() {
  if (!LittleFS.begin()) return false;
  File f = LittleFS.open("/credenciais.txt", "r");
  if (!f) return false;
  credRede     = f.readStringUntil('\n'); credRede.trim();
  credSenha    = f.readStringUntil('\n'); credSenha.trim();
  credApiKey   = f.readStringUntil('\n'); credApiKey.trim();
  credEmail    = f.readStringUntil('\n'); credEmail.trim();
  credSenhaEsp = f.readStringUntil('\n'); credSenhaEsp.trim();
  f.close();
  return credRede.length() && credApiKey.length() && credEmail.length();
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
  bool mfln = cliente.probeMaxFragmentLength(host.c_str(), 443, 1024);
  if (mfln) cliente.setBufferSizes(1024, 1024);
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

bool conectarWiFi() {
  if (WiFi.status() == WL_CONNECTED) return true;
  WiFi.mode(WIFI_STA);
  WiFi.begin(credRede.c_str(), credSenha.c_str());
  unsigned long inicio = millis();
  bool estadoLed = false;
  while (WiFi.status() != WL_CONNECTED && millis() - inicio < 30000) {
    estadoLed = !estadoLed;
    digitalWrite(LED_BUILTIN, estadoLed ? LOW : HIGH);
    delay(250);
    Serial.print(".");
  }
  Serial.println();
  digitalWrite(LED_BUILTIN, HIGH); // apaga quando encontra a rede
  return WiFi.status() == WL_CONNECTED;
}

// Roda logo no boot, antes de qualquer outra conexao.
// Assim o download usa a memoria toda, sem outra conexao TLS disputando.
void atualizarNoBootSePedido() {
  if (!LittleFS.exists("/atualizar.flag")) return;
  LittleFS.remove("/atualizar.flag");

  Serial.println("Pedido de atualizacao encontrado. Conectando ao Wi-Fi...");
  if (!conectarWiFi()) {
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
    ESPhttpUpdate.setLedPin(LED_BUILTIN, LOW);
    t_httpUpdate_return resultado = ESPhttpUpdate.update(clienteUpdate, urlFirmware);
    if (resultado == HTTP_UPDATE_OK) {
      Serial.println("Atualizacao instalada. Reiniciando...");
      delay(1000);
      ESP.restart();
    }
    Serial.print("Falha na atualizacao: ");
    Serial.println(ESPhttpUpdate.getLastErrorString());
    delay(3000);
  }
  Serial.println("Atualizacao falhou. Voltando a operacao normal.");
}

bool loginFirebase() {
  if (idToken.length() && millis() < tokenExpiraEm) return true;
  WiFiClientSecure cliente;
  cliente.setInsecure();
  HTTPClient http;
  http.setTimeout(15000);
  String url = "https://identitytoolkit.googleapis.com/v1/accounts:signInWithPassword?key=" + credApiKey;
  http.begin(cliente, url);
  http.addHeader("Content-Type", "application/json");
  String corpo = "{\"email\":\"" + credEmail + "\",\"password\":\"" + credSenhaEsp + "\",\"returnSecureToken\":true}";
  int codigo = http.POST(corpo);
  String resposta = http.getString();
  http.end();
  if (codigo != 200) {
    Serial.print("Login Firebase falhou: ");
    Serial.println(codigo);
    Serial.println(resposta);
    return false;
  }
  idToken = extrairJson(resposta, "idToken");
  tokenExpiraEm = millis() + 50UL * 60UL * 1000UL;
  Serial.println("Login Firebase OK");
  return idToken.length() > 0;
}

int requisicaoFirebase(String metodo, String caminho, String corpo, String *respostaOut = nullptr) {
  if (!conectarWiFi() || !loginFirebase()) return -1;
  WiFiClientSecure cliente;
  cliente.setInsecure();
  HTTPClient http;
  http.setTimeout(15000);
  String url = String("https://") + FIREBASE_HOST + caminho + ".json?auth=" + idToken;
  http.begin(cliente, url);
  http.addHeader("Content-Type", "application/json");
  int codigo;
  if (metodo == "PUT") codigo = http.PUT(corpo);
  else if (metodo == "POST") codigo = http.POST(corpo);
  else codigo = http.GET();
  if (respostaOut) *respostaOut = http.getString();
  http.end();
  if (codigo == 401 || codigo == 403) idToken = "";
  return codigo;
}

String montarJsonLeitura() {
  float tempDHT = dht.readTemperature();
  float umidade = dht.readHumidity();
  float tempBMP = bmpAtivo ? bmp.readTemperature() : NAN;
  float pressaoLocal = bmpAtivo ? bmp.readPressure() / 100.0F : NAN;
  float pressao = bmpAtivo ? bmp.seaLevelForAltitude(ALTITUDE_LOCAL, pressaoLocal) : NAN;
  float orvalho = (!isnan(tempDHT) && !isnan(umidade)) ? pontoOrvalho(tempDHT, umidade) : NAN;
  int luz = map(analogRead(pinoLDR), 0, 1023, 0, 100);
  time_t agora = time(nullptr);

  String json = "{";
  json += "\"versao\":\"" + String(VERSAO) + "\",";
  json += "\"timestamp\":" + String((unsigned long)agora) + ",";
  json += "\"tempDHT\":" + String(tempDHT, 2) + ",";
  json += "\"tempBMP\":" + String(tempBMP, 2) + ",";
  json += "\"umidade\":" + String(umidade, 1) + ",";
  json += "\"pressao\":" + String(pressao, 2) + ",";
  json += "\"orvalho\":" + String(orvalho, 2) + ",";
  json += "\"luz\":" + String(luz) + ",";
  json += "\"sinal\":" + String(WiFi.RSSI()) + ",";
  json += "\"comando\":" + String(ultimoComandoExecutado);
  json += "}";
  return json;
}

void enviarLeitura(bool historico) {
  String json = montarJsonLeitura();
  int codigo = requisicaoFirebase(historico ? "POST" : "PUT",
                                  historico ? "/estacao/historico" : "/estacao/atual",
                                  json);
  Serial.print(historico ? "Historico" : "Atual");
  Serial.print(": HTTP ");
  Serial.println(codigo);
}

// Comando de atualizacao agora vem do Firebase.
// Anota o pedido na flash e reinicia; quem baixa e atualizarNoBootSePedido().
void consultarComando() {
  String resposta;
  int codigo = requisicaoFirebase("GET", "/comando/atualizar", "", &resposta);
  if (codigo != 200) return;
  long comando = resposta.toInt();
  if (comando <= 0) return;

  long ultimo = 0;
  File f = LittleFS.open("/ultimo-comando.txt", "r");
  if (f) {
    ultimo = f.readString().toInt();
    f.close();
  }
  if (comando <= ultimo) return;

  File g = LittleFS.open("/ultimo-comando.txt", "w");
  if (g) {
    g.print(comando);
    g.close();
  }
  File flag = LittleFS.open("/atualizar.flag", "w");
  if (flag) {
    flag.print("1");
    flag.close();
  }
  Serial.println("Comando de atualizacao recebido. Reiniciando...");
  delay(1000);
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

  File fc = LittleFS.open("/ultimo-comando.txt", "r");
  if (fc) { ultimoComandoExecutado = fc.readString().toInt(); fc.close(); }

  atualizarNoBootSePedido();

  Serial.print("Conectando ao Wi-Fi");
  if (conectarWiFi()) {
    Serial.print("Conectado! IP: ");
    Serial.println(WiFi.localIP());
  }

  configTime(-3 * 3600, 0, "pool.ntp.org", "time.google.com");

  loginFirebase();
  enviarLeitura(false);
  enviarLeitura(true);
  Serial.print("Versao: "); Serial.println(VERSAO);
  ultimoEnvio = millis();
  ultimoHistorico = millis();
  ultimaConsultaComando = millis();
}

void loop() {
  if (millis() - ultimoEnvio >= intervaloEnvio) {
    ultimoEnvio = millis();
    enviarLeitura(false);
  }
  if (millis() - ultimoHistorico >= intervaloHistorico) {
    ultimoHistorico = millis();
    enviarLeitura(true);
  }
  if (millis() - ultimaConsultaComando >= intervaloComando) {
    ultimaConsultaComando = millis();
    consultarComando();
  }
  delay(100);
}
