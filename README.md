# GuardBox

SpeedGuard (alerta de radares) + TacoGuard (horas do tacógrafo) num aparelho dedicado para o caminhão, com tela de 4.3" e GPS próprio. Não depende do celular.

Autor: Luiz Alberto Cardoso — tecsattv@gmail.com

## Peças

| Peça | Modelo |
|---|---|
| Placa com tela | Guition **JC4880P443C** (ESP32-P4 + ESP32-C6, 4.3" 480×800 IPS touch, 32 MB PSRAM, 16 MB flash) |
| GPS | u-blox **MAX-M10S** (GOOUUU) com antena ativa LNA 2 estágios |
| Cabo | JST **MX 1.25 mm, 4 pinos** |
| Alimentação | Carregador de isqueiro 12/24 V → USB-C (conector 4 da placa) |
| Ponte para o tacógrafo | **ESP32-WROOM-32D** DevKitC (ESP32 original, com Bluetooth clássico) |
| Fios da ponte | Jumpers fêmea-fêmea 20 cm |

## Ligação do GPS (conector 9 – MX1.25 4P UART)

| GPS | Placa |
|---|---|
| VCC | 3,3 V (ou 5 V) do conector 9 |
| GND | GND |
| TX | RX da placa |
| RX | TX da placa |

⚠️ Os pinos do conector 9 ainda têm de ser confirmados pelo esquema da Guition. Não use o conector 7 (UART0, gravação/depuração).

A antena vai colada no para-brisa, virada para cima, longe do canto da antena Wi-Fi da placa.

## Ponte para o tacógrafo (VDO DTCO)

O tacógrafo (DTCO-20876740) usa **Bluetooth clássico**; o ESP32-C6 da placa só tem BLE.
Por isso um ESP32 original liga-se ao DTCO e passa os dados à placa pela serial.

| ESP32 (ponte) | JC4880P443 (barra de pinos 2×13) |
|---|---|
| 5V | 5V |
| GND | GND |
| GPIO17 (TX2) | GPIO29 (RX da placa) |
| GPIO16 (RX2) | GPIO28 (TX da placa) |

Não usar os pinos TX/RX marcados da ESP32 (serial de gravação).
Ler os dados exige autorizar no tacógrafo com o cartão de condução inserido (consentimento ITS).

## Aviso de velocidade excedida

- Contagem de **1 minuto** (ajustável de 30 a 60 s nos Ajustes) ao passar do limite (90 km/h no caminhão, ajustável de 85 a 100).
- **Bipe no início** da contagem.
- Nos **últimos 20 segundos**: bipe intermitente (1 por segundo) até voltar ao limite.
- No fim: bipe longo e "Tempo excedido"; fica registado como infração.

## Paleta de cores (Ajustes)

- **Tema:** Escuro, Claro ou Automático (claro de dia, escuro das 19h às 7h).
- **Cor de destaque:** Verde (padrão, a do SpeedGuard), Azul, Ciano, Laranja, Roxo ou Cinza — muda botões, velocímetro, barras e tela de início.
- Vermelho e amarelo ficam reservados aos alertas (excesso de velocidade, radar), em qualquer paleta.
- A escolha fica guardada e volta ao ligar a placa.

## Vozes

A placa não tem sintetizador de voz: as frases são **gravadas antes** (voz feminina e masculina, em PT, EN, ES e FR) e guardadas como arquivos no cartão SD. A placa só toca o arquivo certo pelo alto-falante.

Frases previstas:
- "Atenção. Velocidade acima de 90" (início da contagem)
- "Faltam vinte segundos"
- "Velocidade excedida. Tempo excedido"
- "Radar a mil metros. Limite 90" · "Quinhentos metros" · "Radar"
- "Caminhão parado. Pausa, martelo ou carga?"

Nos Ajustes: tipo de aviso Voz / Bipe / Mudo e voz Feminina / Masculina.

Todas as vozes são em **português do Brasil**. Para gerá-las com as vozes do Windows (Maria, Daniel, Francisca…):
`tools/gerar_vozes.bat` (clique duplo) → cria `GuardBox_vozes` e `GuardBox_vozes.zip` na Área de Trabalho, uma pasta por voz, 44 frases em pedaços (tipo de radar + distância + limite são juntados pela placa).

## Tela de início (splash)

Ao ligar a placa (ignição), durante **4 segundos**:
- logotipo (escudo com velocímetro), nome **GuardBox** e "SpeedGuard · TacoGuard";
- barra de progresso e ponteiro do velocímetro a subir;
- créditos: **Criado por Luiz Alberto Cardoso** — tecsattv@gmail.com — e a versão atual;
- **som de inicialização** (`sounds/startup.wav`, 4 s): ronco do motor de um Scania 113, tirado do vídeo enviado pelo Luiz, pelo alto-falante.

## Som

`sounds/startup.wav` é o som de inicialização da tela de início (motor do Scania 113, 4 s, trecho do vídeo do Luiz com entrada e saída suaves).

`sounds/bip.wav` é o mesmo bipe do TacoGuard e do SpeedGuard (0,4 s, 44,1 kHz mono). Vai ser usado em todos os avisos da placa, pelo alto-falante do conector 2.

## Estado

- **v0.1.0** – teste do GPS: configura o M10 (115200 baud, 10 Hz, modo automóvel, GPS+Galileo+GLONASS+BeiDou) e mostra velocidade, satélites e posição no monitor série USB.

## Próximas etapas

1. Tela (LVGL) com a velocidade grande e os satélites
2. TacoGuard: martelo ao parar, 4h30, 9/10 h, amplitude 13/15 h, aviso de 90 km/h com bipe
3. SpeedGuard: base de radares e parks no cartão SD, avisos a 1000/800/500/400/300/100 m
4. Sincronização com Firebase e com o celular (Wi-Fi / Bluetooth)

## Reportar radares e avisos pela placa

- Botão **"Reportar"** na tela Radar: grava a posição GPS atual, a via e o sentido.
- Radares: **Radar fixo, Radar móvel, Velocidade média, Semáforo** — com o limite já pronto para tocar (50 a 130 km/h).
- Avisos: **Polícia, Acidente, Fila, Obra, Perigo**.
- Radar fixo, velocidade média e semáforo reportados ficam permanentes depois de confirmados.
- Avisos (polícia, acidente, fila, obra, perigo) somem sozinhos em **6 h**.
- Radar móvel: após **48 h**, quem passa no local recebe a pergunta "Ainda está lá?" — *Sim* mantém por mais 48 h, *Não* remove para todos; sem resposta continua ativo.
- Partilhado com todos pelo Firebase do SpeedGuard no próximo Wi-Fi.

## Adicionar parks pela placa

- Botão **"+ Adicionar park aqui"** na aba Parks: grava a posição GPS atual, a via e o sentido.
- Nome (teclado na tela; se ficar vazio usa "Park 1", "Park 2"…), tipo (Park / Posto / Área) e o que tem (chuveiro, segurança, restaurante).
- Fica guardado no cartão SD e aparece logo na lista dos próximos parks, marcado como seu.
- No próximo Wi-Fi sincroniza com a base de parks partilhada (Firebase) e com o celular.

## Atualização automática (pelo ar)

- A **primeira gravação** é pelo USB-C (conector 4) com um computador (ESP Tool no Chrome/Edge, `guardbox-completo.bin` no endereço `0x0`).
- Depois, a placa liga ao **hotspot do celular**, consulta a versão mais recente em **Releases** do GitHub e, se houver versão nova, pergunta na tela antes de instalar (`guardbox.bin`).
- Cada envio para `main` com versão nova em `main/main.c` (`GUARDBOX_VERSION`) gera uma Release automaticamente.
- A ESP32 da ponte do tacógrafo terá o mesmo sistema.

## Compilar

O GitHub compila sozinho a cada envio (aba **Actions** → artefato `guardbox-firmware`).
`guardbox-completo.bin` grava-se de uma vez no endereço `0x0` (ex.: ESP Web Flasher no Chrome, pelo USB-C).

Localmente: ESP-IDF v5.4 → `idf.py set-target esp32p4 && idf.py build flash monitor`.
