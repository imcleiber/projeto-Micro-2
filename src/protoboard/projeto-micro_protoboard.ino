/*
 * ============================================================================
 *  Projeto 2 - Sistema de Triagem de Objetos por Cor
 *  Disciplina: Microcontroladores
 *  Plataforma: Arduino Uno - versão para a PROTOBOARD
 *  Display: Grove-LCD RGB Backlight V2.0 (I2C)
 *  Biblioteca necessária: "Grove - LCD RGB Backlight" (Seeed Studio),
 *  instalada pelo Gerenciador de Bibliotecas da IDE do Arduino.
 * ============================================================================
 *
 *  FUNCIONAMENTO
 *  1. A esteira (motor CC) fica ligada esperando um objeto.
 *  2. O sensor de presença (botão no Tinkercad / sensor IR na protoboard)
 *     detecta o objeto e a esteira PARA.
 *  3. O LED RGB ilumina o objeto com vermelho, verde e azul; o LDR mede a
 *     luz refletida em cada cor (leitura filtrada pela moda).
 *  4. As leituras são normalizadas para 0-255 (calibração branco/preto) e
 *     classificadas por uma árvore de decisão.
 *  5. A aferição é repetida 3 vezes; o resultado final sai por votação
 *     (2 de 3 votos = vermelho).
 *  6. O LCD mostra o resultado e o servo (PWM) posiciona o desviador.
 *  7. A esteira volta a andar e leva o objeto ao destino.
 *
 *  MAPA DE PINOS
 *  A0      -> LDR (ponto do meio do divisor de tensão)
 *  3, 5, 6 -> LED RGB (vermelho, verde, azul)
 *  7       -> Base do transistor do motor (via resistor de 1 kΩ)
 *  9       -> Sinal do servo motor
 *  2       -> Sensor de presença (LOW = objeto presente)
 *  A4, A5  -> LCD Grove (SDA = fio branco, SCL = fio amarelo)
 * ============================================================================
 */

#include <Wire.h>                     // Comunicação I2C
#include "rgb_lcd.h"                  // LCD Grove RGB Backlight
#include <Servo.h>                    // Servo motor (gera o PWM pelo Timer1 - requisito de PWM)

// ---------------------------------------------------------------------------
// Pinos
// ---------------------------------------------------------------------------
const uint8_t PINO_LDR    = A0;
const uint8_t PINO_LED_R  = 3;
const uint8_t PINO_LED_G  = 5;
const uint8_t PINO_LED_B  = 6;
const uint8_t PINO_MOTOR  = 7;
const uint8_t PINO_SERVO  = 9;
const uint8_t PINO_SENSOR = 2;

// ---------------------------------------------------------------------------
// Tempos (ms)
// TEMPO_POR_COR: quanto tempo cada cor fica acesa antes da leitura. O LDR
// demora para estabilizar; no Tinkercad também dá tempo de mexer no controle
// de luz durante cada cor. Na protoboard, ~150 ms costuma bastar.
// ---------------------------------------------------------------------------
const unsigned long TEMPO_POR_COR      = 800;
const unsigned long TEMPO_RESULTADO    = 1500;  // resultado no LCD antes de religar a esteira
const unsigned long TEMPO_SAIDA_OBJETO = 1000;  // esteira levando o objeto embora
const unsigned long TEMPO_DEBOUNCE     = 30;

// ---------------------------------------------------------------------------
// Filtro de leitura (moda)
// ---------------------------------------------------------------------------
const int NUM_AMOSTRAS = 200;  // máximo de amostras por leitura
const int FREQ_PARADA  = 50;   // se um valor se repetir 50 vezes, para antes

// ---------------------------------------------------------------------------
// Calibração: leitura bruta (0-1023) do PRETO (mínimo) e do BRANCO (máximo)
// em cada cor do LED. Os valores abaixo são para a simulação; na protoboard
// eles PRECISAM ser medidos de novo (ver Monitor Serial).
// ---------------------------------------------------------------------------
const int RED_MIN   = 200;
const int RED_MAX   = 900;
const int GREEN_MIN = 200;
const int GREEN_MAX = 900;
const int BLUE_MIN  = 200;
const int BLUE_MAX  = 900;

/* ---------------------------------------------------------------------------
 * Árvore de decisão (valores já normalizados para 0-255)
 *
 *            vermelho > 180 ?
 *             /          \
 *           não           sim
 *            |             |
 *       OUTRA COR     azul <= 156 ?
 *                      /        \
 *                    sim        não
 *                     |          |
 *                 VERMELHO   OUTRA COR
 * ------------------------------------------------------------------------- */
const int LIMIAR_VERMELHO = 180;
const int LIMIAR_AZUL     = 156;

// Votação
const int NUM_AFERICOES = 3;
const int VOTOS_MINIMOS = 2;

// Posições do servo (graus)
const int ANGULO_VALIDO   = 45;   // objetos vermelhos
const int ANGULO_INVALIDO = 135;  // outras cores
const int ANGULO_INICIAL  = 90;

rgb_lcd lcd;  // endereços I2C (0x3E texto, 0x62 luz de fundo) definidos pela biblioteca
Servo separador;

// ===========================================================================
// Esteira e sensor
// ===========================================================================

// Liga (true) ou desliga (false) a esteira pelo transistor do pino 7
void ligarEsteira(bool ligar) {
  digitalWrite(PINO_MOTOR, ligar ? HIGH : LOW);
}

// Retorna true se há objeto no ponto de inspeção.
// O sensor fica em LOW quando detecta (INPUT_PULLUP). A segunda leitura,
// depois de um pequeno atraso, evita falsos disparos (debounce).
bool objetoPresente() {
  if (digitalRead(PINO_SENSOR) == HIGH) {
    return false;
  }
  delay(TEMPO_DEBOUNCE);
  return digitalRead(PINO_SENSOR) == LOW;
}

// ===========================================================================
// LED RGB e leitura do LDR
// ===========================================================================

// Liga (HIGH) ou desliga (LOW) cada cor do LED RGB.
// As cores são acesas com brilho total; a diferença de intensidade entre
// elas é compensada pela calibração, que tem limites próprios por cor.
void acenderLed(bool r, bool g, bool b) {
  digitalWrite(PINO_LED_R, r);
  digitalWrite(PINO_LED_G, g);
  digitalWrite(PINO_LED_B, b);
}

// Lê o LDR várias vezes e devolve o valor mais frequente (moda).
// Para caber na memória do Uno (2 KB), as leituras de 0-1023 são agrupadas
// em 256 faixas de 4 valores (leitura >> 2), usando um vetor de 256 bytes.
int lerFiltrado() {
  static uint8_t freq[256];
  memset(freq, 0, sizeof(freq));

  int maiorFreq = 0;
  int moda = 0;

  for (int i = 0; i < NUM_AMOSTRAS; i++) {
    uint8_t faixa = analogRead(PINO_LDR) >> 2;  // 0-1023 -> 0-255
    freq[faixa]++;

    if (freq[faixa] > maiorFreq) {
      maiorFreq = freq[faixa];
      moda = faixa;
    }
    if (freq[faixa] >= FREQ_PARADA) {
      break;  // valor já claramente dominante
    }
  }
  return moda * 4 + 2;  // volta para a escala 0-1023 (centro da faixa)
}

// Acende uma cor, espera o LDR estabilizar e devolve a leitura filtrada
int lerComCor(bool r, bool g, bool b, const char* nome) {
  lcd.setCursor(0, 1);
  lcd.print("Lendo: ");
  lcd.print(nome);
  lcd.print("        ");  // apaga restos da mensagem anterior

  acenderLed(r, g, b);
  delay(TEMPO_POR_COR);
  return lerFiltrado();
}

// Converte uma leitura bruta para 0-255 usando os limites de calibração
int normalizar(int valor, int minimo, int maximo) {
  long convertido = map(valor, minimo, maximo, 0, 255);
  return constrain(convertido, 0, 255);
}

// Faz uma aferição completa (R, G, B). Os valores normalizados (0-255)
// são devolvidos nas variáveis r, g e b, passadas por referência (&).
void aferir(int &r, int &g, int &b) {
  int brutoR = lerComCor(HIGH, LOW, LOW, "Vermelho");
  int brutoG = lerComCor(LOW, HIGH, LOW, "Verde");
  int brutoB = lerComCor(LOW, LOW, HIGH, "Azul");
  acenderLed(LOW, LOW, LOW);

  r = normalizar(brutoR, RED_MIN, RED_MAX);
  g = normalizar(brutoG, GREEN_MIN, GREEN_MAX);
  b = normalizar(brutoB, BLUE_MIN, BLUE_MAX);

  // Valores brutos aparecem no Serial para ajudar na calibração
  Serial.print("  Bruto  R:");  Serial.print(brutoR);
  Serial.print(" G:");          Serial.print(brutoG);
  Serial.print(" B:");          Serial.println(brutoB);
  Serial.print("  Calib. R:");  Serial.print(r);
  Serial.print(" G:");          Serial.print(g);
  Serial.print(" B:");          Serial.println(b);
}

// ===========================================================================
// Decisão
// ===========================================================================

// Árvore de decisão: true se a leitura for classificada como vermelho
// (o verde é medido e mostrado no Serial, mas não entra na decisão)
bool ehVermelho(int r, int b) {
  if (r <= LIMIAR_VERMELHO) {
    return false;
  }
  return b <= LIMIAR_AZUL;
}

// Repete a aferição NUM_AFERICOES vezes e decide por maioria de votos
bool classificarObjeto(int* votosVermelho) {
  *votosVermelho = 0;

  for (int i = 1; i <= NUM_AFERICOES; i++) {
    lcd.clear();
    lcd.setCursor(0, 0);
    lcd.print("Afericao ");
    lcd.print(i);
    lcd.print("/");
    lcd.print(NUM_AFERICOES);

    Serial.print("Afericao ");
    Serial.print(i);
    Serial.println(":");

    int r, g, b;
    aferir(r, g, b);
    bool voto = ehVermelho(r, b);
    if (voto) {
      (*votosVermelho)++;
    }
    Serial.println(voto ? "  Voto: VERMELHO" : "  Voto: OUTRA COR");
  }
  return *votosVermelho >= VOTOS_MINIMOS;
}

// ===========================================================================
// Saídas: LCD e servo
// ===========================================================================

void mostrarAguardando() {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print("Triagem por cor");
  lcd.setCursor(0, 1);
  lcd.print("Aguardando...");
}

void mostrarResultado(bool vermelho, int votos) {
  lcd.clear();
  lcd.setCursor(0, 0);
  lcd.print(vermelho ? "Eh vermelho" : "Outra cor");
  lcd.setCursor(0, 1);
  lcd.print("Votos: ");
  lcd.print(votos);
  lcd.print("/");
  lcd.print(NUM_AFERICOES);
}

// ===========================================================================
// setup e loop
// ===========================================================================

void setup() {
  Serial.begin(9600);

  pinMode(PINO_LED_R, OUTPUT);
  pinMode(PINO_LED_G, OUTPUT);
  pinMode(PINO_LED_B, OUTPUT);
  pinMode(PINO_MOTOR, OUTPUT);
  pinMode(PINO_SENSOR, INPUT_PULLUP);

  acenderLed(LOW, LOW, LOW);

  separador.attach(PINO_SERVO);
  separador.write(ANGULO_INICIAL);

  lcd.begin(16, 2);
  lcd.setRGB(255, 255, 255);  // luz de fundo branca
  mostrarAguardando();

  ligarEsteira(true);
  Serial.println("Sistema iniciado - esteira ligada");
}

void loop() {
  // Sem objeto: a esteira continua andando
  if (!objetoPresente()) {
    return;
  }

  // 1. Objeto detectado: para a esteira
  ligarEsteira(false);
  Serial.println("\nObjeto detectado - esteira parada");

  // 2. Aferição + árvore de decisão + votação
  int votos;
  bool vermelho = classificarObjeto(&votos);

  // 3. Resultado no LCD e no Serial
  mostrarResultado(vermelho, votos);
  Serial.println(vermelho ? "RESULTADO: Eh vermelho" : "RESULTADO: Outra cor");

  // 4. Servo posiciona o desviador para o destino correto
  separador.write(vermelho ? ANGULO_VALIDO : ANGULO_INVALIDO);
  delay(TEMPO_RESULTADO);

  // 5. Religa a esteira e espera o objeto sair do sensor
  ligarEsteira(true);
  Serial.println("Esteira ligada - levando o objeto");
  while (digitalRead(PINO_SENSOR) == LOW) {
    delay(10);
  }
  delay(TEMPO_SAIDA_OBJETO);

  mostrarAguardando();
}