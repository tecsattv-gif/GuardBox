# GuardBox

SpeedGuard (alerta de radares) + TacoGuard (horas do tacógrafo) + **rádio pela internet** num aparelho dedicado para o caminhão, com tela de 4.3" e GPS próprio. Não depende do celular.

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

## Ligação do GPS (conector INPUT – MX1.25 4 pinos)

Confirmado pelo esquema da Guition: o conector de 4 pinos marcado **INPUT** (CN2) é a porta série da placa. Na placa v3.2 é a ficha branca de baixo, à esquerda das duas entradas USB-C, com a serigrafia **"5V TXD RXD GND"** (da esquerda para a direita). O módulo GOOUUU MAX-M10S tem os furos **V G T R P** e regulador de 3,3 V nas costas, por isso aceita os 5 V; o **P** (impulso de 1 s) não se liga.

| Pino do conector INPUT | Sinal | Liga ao GPS |
|---|---|---|
| 1 | VIN (5 V) | VCC |
| 2 | TX0 (GPIO37) | RX |
| 3 | RX0 (GPIO38) | TX |
| 4 | GND | GND |

TX da placa vai ao RX do GPS e vice-versa. A consola de testes fica no USB, por isso esta porta fica livre para o GPS.

A antena vai colada no para-brisa, virada para cima, longe do canto da antena Wi-Fi da placa.

## Rádio pela internet (desde a 0.9.0)

O cartão **Rádio** do painel abre a rádio; o botão do cartão liga e para sem sair do painel. O motor é o do projeto [RadioNet](https://github.com/tecsattv-gif/radionet) (pasta `main/radio/`).

- **Rádios:** as do app WebRádio, pelo **código da lista** (escreve-se na tela: Rádio > roda dentada > Código da lista). Favoritas, busca na internet por nome, estilo e país, guardar e apagar.
- **Som:** no alto-falante da placa ou, com a ESP32 dos fios, por **Bluetooth** no rádio do caminhão (Pioneer). Equalizador de 5 bandas, um volume para cada saída.
- **Controle pelo telefone ou computador**, na mesma rede: Rádio > roda dentada > Controle pelo telefone.
- **Avisos dos radares e do tacógrafo:** saem **sempre** no alto-falante da placa. Com o Bluetooth ligado saem também lá, com a música mais baixa enquanto falam. No Bluetooth chegam um pouco depois. Se o rádio do caminhão estiver noutra fonte, ouvem-se só na placa.
- **Internet:** só pelo Wi-Fi da própria placa. Enquanto baixa um programa novo do GuardBox, a música faz uma pausa.

**Proteção:** a rádio corre à parte e com a memória grande (PSRAM). Começa desligada e volta como estava. Com reinícios por erro seguidos (menos de 10 minutos entre eles), ao segundo a rádio fica parada e ao quarto nem arranca: o cartão diz "Desligada" e volta a ligar-se tocando nele. Radares e tacógrafo continuam.

**Memória:** as definições da rádio ficam nos últimos 256 KB da partição `storage`, longe das jornadas do TacoGuard. A tabela de partições é a mesma, por isso a atualização pela internet serve.

### ESP32 dos fios

A mesma ESP32-WROOM-32D da ponte, com **os mesmos fios**, passa a levar o som ao Bluetooth. Precisa do programa da **plaquinha** do RadioNet (`atualizacao/plaquinha.bin`, 0.5.0 ou mais nova), gravado uma vez por USB. Os dados do tacógrafo já vêm do app TacoGuard do telefone pelo Wi-Fi e não dependem dela. Quem quiser a ponte antiga escolhe-a em Rádio > roda dentada > ESP32 dos fios > Mudar.

## Ponte para o tacógrafo (VDO DTCO)

O tacógrafo (DTCO-20876740, **DTCO 4.1**) usa **Bluetooth de baixo consumo (BLE)**, como mostrou o registo da app TacoGuard do telemóvel (que já recebe os dados ao vivo). A ESP32 da ponte liga-se ao DTCO e passa os dados à placa pela serial; também dá internet à placa pelo Wi-Fi dela.

| ESP32 (ponte) | JC4880P443 (barra de pinos 2×13) |
|---|---|
| 5V | 5V |
| GND | GND |
| GPIO17 (TX2) | GPIO29 (RX da placa) |
| GPIO16 (RX2) | GPIO28 (TX da placa) |

Não usar os pinos TX/RX marcados da ESP32 (serial de gravação).
Ler os dados exige, no tacógrafo com o cartão de condução inserido, responder **sim** a **"publicar"** (consentimento ITS).

### Programa da ponte (pasta `ponte/`, versão 0.4.0)

> **Desde a 0.4.0 os dados do tacógrafo vêm da app TacoGuard do telefone pelo Wi-Fi do hotspot** (o DTCO 4.1 não aceitou emparelhar com a ponte). O que está abaixo sobre Bluetooth descreve o código BLE, que fica guardado mas desligado (`USAR_BLE_TACHO 0` em `ponte/main/ponte.c`).


- **Bluetooth de baixo consumo (NimBLE).** Até à 0.2.0 a ponte procurava por Bluetooth clássico e nunca via o DTCO 4.1.
- **Procura** o tacógrafo pelo nome (`DTCO-…`) e, havendo vários (parque de camiões), escolhe o de **sinal mais forte** (o da cabine, acima de −75 dBm); guarda-o e daí em diante só aceita esse (liga-se direto ao endereço guardado e volta a procurar se não der).
- **Emparelha só uma vez**, por **comparação numérica**: o tacógrafo e o GuardBox mostram o mesmo código de 6 números; confirma-se com **OK** no tacógrafo. A chave fica guardada na ponte. Desde a 0.3.1 o emparelhamento só é pedido quando o tacógrafo o exige (ao ligar os avisos), como faz o telefone.
- **Pede os dados como a app TacoGuard** (especificação "Smart tachograph version 2 – Transport protocol for ITS"): serviço de Diagnóstico `fa213def…`, canal de dados `e413960c…` e de créditos `e168d1a6…` (escrever sem resposta + indicação). Dá 2 créditos ao começar e 1 por cada pacote recebido; pede os dados do motorista 1 com ISO 14229 `22 F9xx` (pacote com cabeçalho `01 01`), um por segundo, com o estado (F903) a cada 4 pedidos e a velocidade (F902) a cada 2. Os dados que o tacógrafo diz não ter (`7F 22 31`) deixam de ser pedidos.
- Cada valor vai à placa numa linha `$GB,TD,<DID>,<hex>`. O GuardBox mostra no cartão da ponte (TacoGuard) a **atividade** do tacógrafo, a **condução contínua**, a **pausa acumulada**, a **condução do dia** e **da semana**; e no painel o título do cartão TacoGuard passa a "Tacóg.: <atividade> • <condução contínua>".
- **Uma ligação de cada vez:** o tacógrafo só aceita um aparelho ligado. Com a app TacoGuard do telemóvel ligada ao DTCO, a ponte não consegue ligar (e vice-versa).
- Os bytes recebidos ficam também no cartão SD em `gb/dtco_dados.txt`.

**Primeira ligação:** camião parado, ignição ligada, cartão no leitor 1 → no DTCO: **OK → Entrada condutor 1 → Bluetooth → Emparelhamento → OK**. No GuardBox (TacoGuard) tocar em **Procurar agora**. Quando aparecer **"Código …"** no GuardBox e o mesmo no tacógrafo, carregar em **OK** no tacógrafo. Desligar antes a app do telemóvel (ou o Bluetooth dele).

- **Wi-Fi da ponte (desde a 0.2.0):** o Wi-Fi do ESP32-C6 da placa grande não apanha redes, por isso a ponte liga-se ao hotspot do celular e faz pela placa todos os pedidos à internet (atualização, base de radares e parks, Firebase). A rede escolhida no ecrã Wi-Fi do GuardBox é mandada à ponte; a procura de redes junta as que a ponte vê. Se o Wi-Fi próprio da placa ligar (por exemplo com uma antena IPEX), é esse que se usa.
- **A ponte atualiza-se sozinha:** 90 s depois de o GuardBox arrancar (com a ponte no Wi-Fi), ele pede-lhe que instale a mesma versão (`guardbox-ponte.bin` da Release); ela não regrava se já tiver essa versão. Desde a 0.3.0 a ponte faz **uma ligação segura de cada vez** (sem PSRAM não há memória para duas): antes, a atualização dela falhava porque a placa fazia pedidos à internet ao mesmo tempo. Agora a placa não pede nada enquanto a ponte se atualiza, e a ponte tenta até 3 vezes. Tem duas áreas de programa e volta à anterior se a nova não arrancar.

**Gravar a ponte (só uma vez, pelo micro-USB):** arquivo `guardbox-ponte-completo.bin` (em Releases ou no artefato do Actions), endereço `0x0`, com o ESP Web Flasher no Chrome/Edge ou o app ESPFlash no celular. Se não gravar, segurar o botão **BOOT** da ESP32 ao ligar o cabo.

Protocolo entre a ponte e a placa (UART **921600**, linhas de texto; textos livres em base64, dados da internet com CRC32):

| Sentido | Linha | Significado |
|---|---|---|
| ponte → placa | `$GB,EST,<estado>,<detalhe>` | INICIO, PROCURA, LIGANDO, PIN, LIGADO, SEMALVO, ERRO |
| ponte → placa | `$GB,VIS,<mac>,<nome>` | aparelho Bluetooth visto |
| ponte → placa | `$GB,PIN?,<mac>` | o tacógrafo pede para escrever um código |
| ponte → placa | `$GB,NUM,<código>` | código do emparelhamento (o mesmo aparece no tacógrafo) |
| ponte → placa | `$GB,DAD,<hex>` | bytes recebidos do tacógrafo (registo) |
| ponte → placa | `$GB,TD,<did>,<hex>` / `$GB,TDX,<did>,<código>` | valor de um dado do tacógrafo / dado recusado |
| placa → ponte | `$GB,PIN,<dígitos>` | PIN escrito na tela |
| placa → ponte | `$GB,MAC,<mac>` / `$GB,ESQ` / `$GB,PROC` | ligar a este aparelho / esquecer / procurar |
| placa → ponte | `$GB,ENV,<hex>` | mandar bytes ao tacógrafo (canal de dados) |
| placa → ponte | `$GB,WIFI,<ssid>,<senha>` / `$GB,WPROC` | rede a usar / procurar redes |
| ponte → placa | `$GB,WEST,<estado>,<rssi>,<ssid>` / `$GB,WREDE,…` / `$GB,WFIM,<n>` | estado do Wi-Fi / redes vistas |
| placa → ponte | `$GB,REQ,<id>,<método>,<url>,<n>` + `$GB,RQB,<id>,<corpo>` + `$GB,RQE,<id>` | pedido HTTPS |
| ponte → placa | `$GB,RSL,<id>,<tamanho>` / `$GB,RSD,<id>,<crc>,<dados>` / `$GB,RSE,<id>,<código>,<total>` | resposta |
| placa → ponte | `$GB,OTA,<tag>` → `$GB,OEST,<estado>,<%>` | a ponte atualiza-se com a versão `<tag>` |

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
- logotipo (escudo com velocímetro, o ponteiro sobe e o arco enche);
- nome **GuardBox** e "SpeedGuard • TacoGuard";
- barra de progresso;
- créditos: **Criado por Luiz Alberto Cardoso** — tecsattv@gmail.com — e a versão atual.

Sem som de motor e sem imagem do Scania (retirados a pedido do Luiz).

## Som

`sounds/bip.wav` é o mesmo bipe do TacoGuard e do SpeedGuard (0,4 s, 44,1 kHz mono). Vai ser usado em todos os avisos da placa, pelo alto-falante do conector 2.

## Painel (versão 0.2.0)

Tela deitada (800×480):
- **Velocidade grande** no meio de um arco de velocímetro (0 a 130 km/h): verde normal, amarela a 3 km/h do limite, vermelha acima.
- Hora local (Portugal, com horário de verão automático) e número de satélites no topo.
- Cartões à direita: limite do caminhão (90 km/h), estado do GPS (OK / procurando satélites / sem sinal — verificar o cabo) com HDOP, TacoGuard e próximo park do SpeedGuard.
- **Velocidade excedida**: faixa vermelha com contagem de 1 minuto acima de 90; pisca nos últimos 20 s; no fim "tempo excedido". (Os bipes entram quando o som estiver ligado.)

## Estado

- **v0.1.0** – teste do GPS: configura o M10 (115200 baud, 10 Hz, modo automóvel, GPS+Galileo+GLONASS+BeiDou) e mostra velocidade, satélites e posição no monitor série USB.
- **v0.2.0** – tela ligada: ST7701S por MIPI-DSI (2 vias, 500 Mbps), toque GT911, LVGL 8.3 deitado com rotação por hardware (PPA); tela de abertura e painel de velocidade; GPS no conector INPUT (GPIO37/38); tabela de partições com duas áreas de programa (para a atualização pelo ar); ESP-IDF 5.5.
- **v0.9.1** – **reinícios com a rádio a tocar.** O registo da placa confirmou a causa: a memória interna acabava (5 KB livres) e a biblioteca do Wi-Fi reiniciava a placa (`transport_drv_sta_tx`). Os objetos das telas da rádio ocupavam essa memória.
  - Os objetos de **todas as telas** passam para a PSRAM (`main/lv_psram.h`), e cada ligação à internet guarda metade do que guardava à espera (16 KB).
  - Pilhas maiores nas tarefas da rádio, também na PSRAM.
  - Proteção mais forte: ao quarto reinício seguido a rádio nem arranca.
  - Nos Ajustes da rádio aparece a memória interna livre.
- **v0.9.0** – **rádio pela internet** com lista do app, favoritas, busca, equalizador, Bluetooth e controle pelo telefone (ver acima). Os cartões do painel ficaram mais baixos para caber o da rádio. As telas e a mistura do som com os avisos foram testadas no computador; na placa ainda não.
- **v0.8.34** – **reinícios inesperados.** Na 0.8.33 a placa reiniciou sozinha duas vezes numa viagem. A causa ainda não está confirmada; esta versão tira o suspeito mais provável e passa a registar o motivo.
  - **Mais memória interna livre:** as ligações seguras à internet passam para a PSRAM e a temperatura deixa de ter tarefa própria. A biblioteca do Wi-Fi (ESP-Hosted) reinicia a placa quando fica sem memória interna ou perde a comunicação com o ESP32-C6.
  - **Temperatura no local** nas Configurações: mostra o valor ou o motivo de não haver (sem Wi-Fi, sem GPS, sem resposta).
  - **Registo dos reinícios:** no fim das Configurações aparece "Reinícios inesperados", com a hora, o motivo, o tempo ligado, a memória interna (mínimo livre / maior bloco) e, nas falhas do programa, a tarefa, o endereço e a mensagem. Ligar a corrente e instalar uma atualização não contam. Só aparece se houver algum.
- **v0.8.33** – **temperatura ao lado do relógio.** À direita da data aparece a temperatura do ar no local, em °C.
  - A placa não tem sensor: a temperatura vem do serviço gratuito [Open-Meteo](https://open-meteo.com/) (dados CC BY 4.0, uso não comercial, sem chave), pelo Wi-Fi da própria placa. Para isso é enviada a posição do GPS arredondada a cerca de 1 km.
  - Atualiza de 10 em 10 minutos, ou mais cedo se o caminhão andou 15 km. Aparece cerca de 1 minuto depois de ligar, com GPS e internet; sem dados novos há 40 minutos, desaparece.
  - É a temperatura do ar prevista para a zona, **não a do asfalto**: não serve para saber se há gelo na estrada.
  - Teste no computador: `tools/teste_clima.sh`.
- **v0.8.32** – **desligar e ligar a placa em andamento já não cria pausas de 0 min.** Se o GuardBox se desligar durante a condução e voltar em até 5 minutos com o caminhão já a andar (15 km/h ou mais), esse tempo conta como condução e a jornada segue sem corte. Se voltar parado, ou passados mais de 5 minutos, conta como pausa, como antes. Os quilómetros feitos com a placa desligada não entram no total. As jornadas já gravadas não mudam.
- **v0.8.31** – **a atualização não atrapalha a condução.** Só a atualização fica travada em andamento; todas as outras funções continuam como estavam.
  - A caixa **Atualizar** sai do ecrã quando o caminhão arranca e volta na paragem seguinte. Se arrancar a meio da descarga, ela continua por trás, sem tapar o velocímetro (o progresso vê-se em Configurações).
  - A placa **só reinicia com o caminhão parado**: se andou durante a descarga, espera até estar 10 s parado. Num túnel, sem GPS, considera que continua a andar.
  - A caixa subiu: o cartão "Camião parado" já não tapa os botões.
  - Sem Wi-Fi depois de tocar em Atualizar, a caixa avisa "Sem Wi-Fi: veja o hotspot" e começa sozinha quando ele voltar. Tocar em **Procurar** durante a descarga já não a perturba.
  - TacoGuard: letras maiores em Pausa / Martelo / Carga, para ler ao sol.
  - Teste no computador: `tools/teste_ota.sh`.
- **v0.8.30** – **texto da atualização mais claro.** Em Configurações → Atualização automática, quando há versão nova, aparece a que está instalada e a que foi encontrada: "Instalada: 0.8.30 • Nova: 0.8.31". Com o caminhão a andar acrescenta "(pare para instalar)", porque a caixa **Atualizar** só abre com ele parado.
- **v0.8.29** – **barra da amplitude no painel.** Com a jornada aberta aparece, entre o velocímetro e os cartões, uma barra vertical com o nome **AMPLITUDE** ao lado. Enche de baixo para cima desde o início da jornada.
  - **Europa:** a barra vai até às **15 h**, com um corte branco nas **13 h**. Por baixo diz quanto falta: primeiro para as 13 h; passadas essas, para as 15 h, se ainda há descansos reduzidos na semana.
  - **Brasil:** ao escolher Brasil, a barra passa a ir só até às **13 h**, sem corte.
  - **Cores:** verde até às 13 h, amarela entre as 13 h e as 15 h, vermelha passado o limite ("passou 0h12"). Sem descansos reduzidos disponíveis fica vermelha logo nas 13 h.
  - Tocar nela abre o TacoGuard. Some com a jornada fechada. Com o aviso de velocidade no ecrã a barra continua, só sai o texto do tempo.
- **v0.8.28** – **hora automática pelo GPS.** Em Configurações → Fuso horário há o botão **Automático (GPS)**, que fica ligado por omissão (menos com as regras do Brasil): o relógio segue o país onde o caminhão está.
  - Muda depois de **2 minutos** seguidos no país novo; ao ligar a placa, vale logo a primeira posição. No mar (ferry) fica a hora que tinha. Junto à fronteira o erro do mapa pode chegar a cerca de 1 km.
  - **Horário de verão** só onde existe: UE, Reino Unido, Suíça, Noruega, Balcãs e Ucrânia (último domingo de março a último domingo de outubro). Turquia, Bielorrússia, Rússia ocidental, Kaliningrado e Islândia têm a hora certa, sem verão. O Brasil também não tem, e escolhe-se sempre à mão, porque muda as regras.
  - Trocar de hora não mexe nas contagens de condução, pausa e descanso, nem conta uma semana nova se o domingo voltar atrás.
  - Escolher um fuso à mão desliga o automático. O mapa (Natural Earth, domínio público) vai no programa: funciona sem internet. Gera-se com `tools/gerar_fusos.js`; teste no computador: `tools/teste_fuso.sh`.
  - **Minutos certos:** a condução arredonda para cima, como no tacógrafo, e somada ao que falta dá sempre 4h30 (antes podia dar 4h29).
- **v0.8.27** – **barra da condução no rodapé do painel.** Com a jornada aberta aparece em baixo, a toda a largura, a condução desde a última pausa: o tempo feito à esquerda, a barra verde (a cor da condução) a encher até às **4h30** (Brasil: **5h30**) e à direita quanto falta. Passado o limite fica vermelha e diz quanto passou. Com a pausa completa volta a zero. Tocar nela abre o TacoGuard. Some com a jornada fechada e enquanto o aviso de velocidade está no ecrã.
- **v0.8.26** – **coordenadas também no martelo e na condução.** No detalhe da jornada, todas as atividades mostram onde começaram: pausa, carga e martelo, o sítio onde parou; condução, o sítio de onde arrancou. Os martelos gravados desde a v0.8.23 já aparecem com coordenadas; as conduções só a partir desta versão. Sem sinal de GPS no primeiro minuto, a condução fica sem coordenadas.
- **v0.8.25** – **atualização que continua de onde parou.** Se a ligação cair a meio da descarga, o GuardBox volta a ligar-se sozinho e continua do mesmo ponto, em vez de falhar com "ESP_FAIL". Só desiste depois de 8 tentativas seguidas sem avançar; mesmo assim, tocar em **Procurar** e **Atualizar** continua de onde estava (enquanto não se desligar a placa). A imagem inteira é confirmada antes de ser usada. A percentagem aparece na caixa. A procura da versão tenta 3 vezes e diz se falta internet ou se o GitHub está a limitar os pedidos. Pela ponte, a descarga recomeça do princípio. Teste no computador: `tools/teste_ota.sh`.
- **v0.8.24** – **regras do Brasil.** Ao escolher **Brasil** no fuso horário (Configurações), o TacoGuard passa a usar a Lei 13.103/2015, já com a decisão do STF na ADI 5322; ao voltar a um fuso da Europa, volta ao Regulamento 561/2006. A troca pede confirmação e não apaga a jornada.
  - **Direção contínua:** 5h30. **Pausa:** 30 min, que se pode dividir; a contagem recomeça com os 30 min completos (a lei deixa ir um pouco além com pausas divididas; o GuardBox é mais apertado de propósito).
  - **Dia:** 8 h + 2 h extra (10 h), a contar direção, martelo e carga. Acordo coletivo que permita mais não é considerado.
  - **Amplitude:** 13 h, para caberem as 11 h seguidas de descanso em cada 24 h; sem descanso reduzido. No círculo do descanso só aparecem as 11 h.
  - **Semana:** horas de trabalho contra 44 h. A refeição de 1 h e o descanso semanal de 35 h aparecem só como lembrete.
  - Teste no computador: `tools/teste_taco.sh`.
- **v0.8.23** – **coordenadas nas pausas e nas cargas.** No detalhe da jornada (TacoGuard → Jornadas → tocar numa), cada **pausa** e cada **carga** mostra à frente a latitude e a longitude do local (ex.: `10:52–11:12   Pausa   19 min   •   46.58012, 0.34021`). Condução e martelo continuam sem coordenadas. Na lista, "Carga / descarga" passa a "Carga", para caber tudo numa linha. A posição é guardada ao parar; se não havia sinal de GPS, fica a primeira boa enquanto está parado. As pausas e cargas feitas antes desta versão não têm coordenadas. Teste no computador: `tools/teste_tacopos.c`.
- **v0.8.22** – **correção: parado e sem conseguir pôr em pausa.** Parado, o GPS pode marcar 5 ou 6 km/h por engano; o GuardBox achava que o caminhão andava, ficava em Condução e escondia os botões Pausa, Martelo e Carga. Agora confirma também com o tacógrafo (se ele marca Descanso, Disponível ou Trabalho, está parado) e com a posição (menos de 15 m em 30 s = parado). A pausa também já não é interrompida por esse erro do GPS. A 15 km/h ou mais conta sempre como condução. Teste no computador: `tools/teste_mov.c`.
- **v0.8.21** – **título certo na lista de parks.** Parado, a lista mostra os parks em qualquer direção e o título passa a "Parks mais próximos"; a andar (12 km/h ou mais) mostra só os da frente, com "Parks à frente, no seu sentido".
- **v0.8.20** – **radares e parks da Europa dentro do próprio GuardBox.** A base do SpeedGuard (cerca de 42 mil radares e 42 mil parks) passa a vir em cada versão: funciona sem cartão SD e sem Wi-Fi, logo que há GPS. Antes, sem cartão, dependia de descarregar a base e o cartão do painel ficava em "Sem base: precisa de cartão SD ou Wi-Fi". Corrigido também: junto ao mar, um pedaço sem dados fazia repetir todas as descargas de 10 em 10 s; e uma descarga falhada apagava a base já carregada. A leitura dos dados da internet passa a usar a PSRAM, para não faltar memória ao Wi-Fi. A tela **Base** mostra a data da base e a última resposta da internet.
- **v0.8.19** – **martelo no círculo do velocímetro.** Parado em **Martelo**, o velocímetro vira contador, como na carga: "MARTELO" em cima, o tempo em horas:minutos no número grande (ex.: 0:04), arco amarelo que dá uma volta por hora e por baixo "não é pausa". Ao andar volta a ser velocímetro. A barra do rodapé deixa de existir: todas as contagens estão no círculo (para abrir o TacoGuard, tocar no cartão).
- **v0.8.18** – **correção: "pausa feita" com 1 minuto de pausa.** Sem condução desde a última pausa válida (ex.: jornada acabada de abrir), o círculo ficava logo verde e cheio. Agora só fica verde quando a pausa em curso completa mesmo os 45 min (ou 30 na 2.ª parte). Uma pausa feita antes de conduzir deixa de contar como 1.ª parte (15 min) da pausa repartida, e a pausa completa fica gravada mesmo que a placa desligue a meio. No círculo da carga o texto passa a "não é pausa" (o anterior quase tocava no arco).
- **v0.8.17** – **carga/descarga no círculo do velocímetro.** Parado em **Carga**, o velocímetro vira contador, como na pausa: "CARGA" em cima, o tempo em horas:minutos no número grande (ex.: 0:25), arco amarelo que dá uma volta por hora e por baixo "não conta como pausa". Ao andar volta a ser velocímetro. O rodapé fica só para o martelo. No cartão TacoGuard aparece "Carga • <tempo que ainda pode conduzir>", sem cortes.
- **v0.8.16** – **Pausa e Carga funcionam com a jornada aberta já parado.** Se a jornada era aberta com o caminhão já parado, a placa ignorava o toque em Pausa ou Carga e voltava ao Martelo até o caminhão andar e parar de novo. Agora aceita e conta a partir do toque. Depois de uma paragem normal, a primeira escolha continua a valer desde que parou; se o martelo foi escolhido à mão, esse tempo já não passa para a pausa. **Painel:** o número da velocidade fica no meio do círculo (depois do descanso ficava alto demais), com o "km/h" logo por baixo também parado, e sobe um pouco quando aparece a faixa vermelha para não ficar tapado; o cartão do park mostra a distância no título e o nome em até duas linhas; com o tacógrafo ligado, o título do cartão TacoGuard é "Tacóg.: <atividade> • <condução contínua>", sem cortes.
- **v0.8.15** – **pausa e descanso no círculo do velocímetro.** Parado em **pausa**, o velocímetro vira contador: "PAUSA" em cima, os minutos de pausa no número grande, o arco azul enche até aos 45 min (ou 30 na 2.ª parte) e por baixo "faltam X min"; com a pausa feita fica verde ("pausa feita"). Com a **jornada fechada** e parado, o círculo mostra o **DESCANSO** em horas:minutos (ex.: 7:12), o arco enche até às **11 h** com um corte branco nas **9 h** (etiquetas "9h" e "11h") e por baixo as horas a que fecham as 9 h e as 11 h; fica verde passadas as 9 h (se ainda há reduzidos) ou as 11 h. Ao andar volta a ser velocímetro. O rodapé deixa de aparecer na pausa e no descanso; fica só para martelo/carga. **Data** (dd/mm/aa) ao lado do relógio, na barra de cima.
- **v0.8.14** – **descanso diário no rodapé do painel.** Com a jornada fechada aparece em baixo uma barra que enche até às **11 h** de descanso, com um corte branco nas **9 h** (descanso reduzido). Mostra o tempo de descanso e a que horas fecham as 9 h e as 11 h; passadas as 9 h diz "9h feitas" (verde se ainda há reduzidos na semana) e com 11 h fica verde cheia ("11h feitas"). Tocar nela abre o TacoGuard.
- **v0.8.13** – rodapé da pausa: o "faltam X min" arredonda para cima (com 22 min de pausa, faltam 8 para os 30, como no tacógrafo; antes dizia 7).
- **v0.8.12** – **TacoGuard: cartão da amplitude.** Quando o texto ("Início … • 13 h às … • 15 h às … (reduzidos: …)") passava para duas linhas, subia por cima do título "Amplitude da jornada". Agora o texto fica sempre por baixo do título e o cartão cresce.
- **Pausa e descanso no círculo** (v0.8.15): parado em pausa, o velocímetro conta a pausa até aos 45 min; com a jornada fechada, conta o descanso até às 11 h com corte nas 9 h; em carga/descarga, conta o tempo da carga (v0.8.17); em martelo, o tempo do martelo (v0.8.19). Já não há rodapé.
- **v0.8.11** – **contagem da pausa no rodapé do painel.** Com o caminhão parado e a jornada aberta aparece em baixo, a toda a largura, uma barra com os minutos parado (no lugar do "km/h"). Em **pausa** a barra azul enche até aos 45 min (ou 30 min na 2.ª parte da pausa repartida) e diz quanto falta; com a pausa feita fica verde ("pausa feita: 4h30 livres"). Em **martelo/carga** a barra é amarela e mostra "Parado há X min" (não conta como pausa). A conduzir a barra desaparece. Tocar nela abre o TacoGuard.
- **v0.8.10** – **apagar jornada.** Na tela de detalhe de uma jornada do histórico (TacoGuard → Jornadas → tocar numa) há o botão vermelho **Apagar**, no canto de cima à direita. Pede confirmação; depois de apagar aparece em baixo "Jornada apagada" com o botão **Desfazer** durante 8 s. Apaga o resumo e o registo do que se fez. Se a jornada era desta semana, devolve a extensão de 10 h ou o descanso reduzido que ela tinha gastado. A jornada aberta não tem o botão: primeiro encerra-se, depois apaga-se.
- **v0.8.9** – **correção: "pausas 499240h" na jornada.**
  - Logo a seguir a ligar a placa, antes de o GPS dar a hora, o motor tinha "parado desde" = 0. Se nesse momento se tocava em Pausa (no cartão "Camião parado" ou nos botões do TacoGuard), o tempo "desde 1970" passava do martelo para a pausa: a pausa ficava com ~499240 h e o martelo a 0h00.
  - Agora a escolha de pausa/martelo/carga só vale depois de o GPS dar a hora, e o cartão "Camião parado" só aparece a partir daí.
  - Reparo automático: ao ligar, se os totais de uma jornada (aberta ou já no histórico) não cabem na amplitude, o martelo e as pausas são refeitos a partir do registo do que se fez (linha do tempo).
- **v0.8.8** – **tacógrafo pelo telefone (ponte 0.4.0).**
  - Nos testes o DTCO 4.1 nunca aceitou emparelhar com a ponte (erro 13 = não responde ao pedido, erro 7 = corta a ligação), mas aceita o telefone, onde a app TacoGuard já recebe os dados ao vivo. Agora a app TacoGuard (1.16.0) serve esses dados na rede do hotspot (`http://<telefone>:47800/`) e a ponte pede-os de 2 em 2 s ao telefone (o "gateway" do Wi-Fi dela) e passa-os à placa como `$GB,TD`. O GuardBox mostra-os como antes: cartão da ponte, título do cartão TacoGuard no painel e ícone do tacógrafo **verde**.
  - A ponte deixou de usar Bluetooth (o código BLE fica guardado, desligado) para não ocupar o tacógrafo, que só aceita uma ligação. Os botões Escrever PIN / Procurar agora / Esquecer tacógrafo deixam de ter efeito.
  - Estados no cartão: "pelo telefone (app TacoGuard)" (a receber), "a app TacoGuard não está ligada ao tacógrafo", "a app TacoGuard do telefone não responde".
  - **Sem a ponte:** se o Wi-Fi da própria placa (ESP32-C6) estiver ligado ao hotspot, a placa pede ela mesma os dados à app (de 2 em 2 s). O cartão mostra "Tacógrafo pelo telefone" e o ícone fica verde, mesmo com a ESP32 da ponte desligada.
- **v0.8.7** – **ponte 0.3.5: emparelhar logo ao ligar.** O teste mostrou "a emparelhar (5)" (o DTCO exige emparelhamento com código) e "emparelhar falhou (13)" (o pedido feito ~8 s depois de ligar não tinha resposta). Sem chave guardada desse tacógrafo, a ponte pede agora o emparelhamento logo a seguir à ligação, antes de ler os canais, como o telefone.
- **v0.8.6** – **ponte 0.3.4: só o tacógrafo do seu camião; emparelhamento como o telefone.**
  - Num parque com outros camiões a ponte apanhava o primeiro DTCO que visse (no teste ligou ao DTCO-21141295 de outro camião). Agora procura 8 s e fica com o tacógrafo de **sinal mais forte** (o da cabine); tacógrafos com sinal abaixo de −75 dBm são de outros camiões e não são usados. Depois de ligar uma vez, **só aceita esse tacógrafo** (o botão **Esquecer tacógrafo** apaga-o, para mudar de camião).
  - A lista "Vistos" mostra também o sinal de cada aparelho (dBm).
  - Emparelhamento: no teste o DTCO ignorava o pedido (erro 13 = tempo esgotado) feito numa ligação aberta antes de ele estar em "estabel. ligação". Agora, depois de ligar, a ponte espera 4 s a ver se é o tacógrafo a pedir o emparelhamento; se o pedido da ponte esgotar o tempo, desliga e volta a ligar logo, numa ligação nova (como o telefone). O cartão mostra o código do erro que levou ao emparelhamento (ex.: "a emparelhar (5)").
- **v0.8.5** – **ponte 0.3.2: emparelhamento como o telefone.**
  - A ponte apresenta-se ao tacógrafo com "ecrã e teclado" (como o telefone), para o DTCO usar o mesmo tipo de emparelhamento (código nos dois aparelhos + OK no tacógrafo; se pedir para escrever um código, o GuardBox abre o teclado).
  - Cartão da ponte: linha **"Último erro: …"** que fica no ecrã até a ligação dar certo (antes o erro passava em poucos segundos).
- **v0.8.4** – **ponte 0.3.1: a ligação ao tacógrafo já não fica presa.**
  - Na 0.3.0, depois de uma primeira falha, um sinal antigo fazia a operação seguinte parecer falhar logo; a ponte desligava-se a si própria sem parar ("ligação fechada (534)"). Corrigido: o sinal é limpo antes de cada operação.
  - Como a app do telemóvel, a ponte primeiro abre os canais e só pede o emparelhamento (código + OK no tacógrafo) se o tacógrafo o exigir; espera até 90 s pela confirmação.
  - **Ícone do tacógrafo** na barra de cima, à esquerda do ícone de internet: **verde** = ligado e a receber dados do tacógrafo, **amarelo** = a ligar/emparelhar, escondido = sem ligação.
  - Se a ligação cair, o cartão mostra **em que passo** caiu (ex.: "caiu (534): ligar avisos falhou (…)"), para se perceber o problema.
- **v0.8.3** – **tacógrafo por Bluetooth de baixo consumo (ponte 0.3.0).**
  - O DTCO 4.1 só tem BLE: a ponte passou a falar BLE (NimBLE) e pede os dados como a app TacoGuard do telemóvel (ver "Ponte para o tacógrafo"). Emparelha uma vez por comparação de código (OK no tacógrafo).
  - Cartão da ponte no TacoGuard com a atividade, condução contínua, pausa, condução do dia e da semana do tacógrafo; título do cartão TacoGuard no painel com a atividade e a condução contínua do tacógrafo.
  - **Atualização da ponte corrigida:** uma ligação segura de cada vez na ponte; a placa já não a manda atualizar ao reiniciar (ficava sem memória com os pedidos da placa), pede-o 90 s depois de arrancar e não faz pedidos à internet enquanto a ponte se atualiza.
  - Tela TacoGuard: o cartão Atividade ficou mais alto; a linha "há … • jornada desde … • km" já não fica por baixo dos botões Pausa/Martelo/Carga.
- **v0.8.2** – **brilho automático pelo sol.** Em vez do horário fixo 20h–7h, o GuardBox calcula a altura do sol na posição do GPS: com o sol acima de +6° usa o brilho de dia, abaixo de −6° (fim do crepúsculo) o brilho da noite, e entre os dois vai baixando/subindo aos poucos (cerca de 2 % por segundo, sem saltos). Funciona em qualquer país e estação do ano, sem depender do fuso. Sem posição GPS ainda, usa o horário 20h–7h. Nas Configurações a opção chama-se agora **Brilho automático** (Auto / Desligado); os dois brilhos (dia e noite) continuam ajustáveis.
  - **Ícone de internet** na barra de cima, ao lado dos satélites: **verde** = ligado à internet (Wi-Fi da ponte ou da placa), **amarelo** = a ligar, **cinzento apagado** = sem internet.
- **v0.8.1** – **corrige a atualização para a 0.8.0.** A 0.8.0 montava/formatava um SPIFFS de 6 MB no arranque e a placa reiniciava antes de confirmar a versão nova, por isso voltava sozinha à 0.7.2 (proteção de rollback). Agora o registo das jornadas é gravado diretamente na partição "storage", um setor de 4 KB por jornada (cabeçalho "JRN1" + início + eventos), sem sistema de ficheiros e sem formatação.
- **v0.8.0** – **detalhe de cada jornada e contagem maior.**
  - **TacoGuard → Jornadas**: cada jornada é um botão (com data, horas, condução e km); tocar abre a tela da jornada com a **linha do tempo colorida** como no tacógrafo (verde condução, azul pausa, amarelo martelo, laranja carga), os **totais** e a lista **"O que fez"** com hora e duração de cada atividade e a hora de cada infração. Também dá para ver a **jornada atual** até agora.
  - O registo das atividades fica na partição de dados da placa (não precisa do cartão SD), as últimas 28 jornadas; a jornada aberta fica também na NVS. Jornadas anteriores à 0.8.0 só têm o resumo.
  - **Aviso de velocidade excedida maior**: cartão de 460×130 com a contagem em letra grande (56 px) e "Acima de 90 km/h" por cima; no fim mostra "Tempo excedido".
- **v0.7.2** – **tela TacoGuard sem cortes.**
  - Listas que rolam (TacoGuard, Configurações) com mais espaço no fim: a nota do regulamento e o último cartão já sobem acima da moldura.
  - "Condução hoje": "martelo • pausas • 10 h extra: 2" (antes "10 h: 2 esta semana", que encostava à borda); os textos pequenos dos cartões terminam em "…" se não couberem.
- **v0.7.1** – **acertos do painel e modo noturno.**
  - Cartões da direita mais baixos (84 px) e mais juntos: o cartão do SpeedGuard já não fica cortado em baixo.
  - Títulos dos cartões encurtados e limitados à largura ("TacoGuard • abrir", "TacoGuard • pausa 4h10", "SpeedGuard • park"); se algum texto não couber, termina em "…" em vez de sair do cartão.
  - Cartão GPS mostra "GPS OK • HDOP 0.7" (antes "precisão 0.7", sem unidade).
  - **Modo noturno** nas Configurações: Auto / Desligado e **Brilho à noite** (por omissão 30%). Das 20h às 7h (hora local do fuso escolhido) o ecrã usa o brilho da noite; ao arrastar um dos brilhos, vê-se logo o efeito.
- **v0.7.0** – **internet pelo Wi-Fi da ponte.** Quando o Wi-Fi do ESP32-C6 não liga, a atualização automática, a base de radares/parks e o Firebase passam pela ESP32 da ponte (ponte 0.2.0, fios a 921600 baud). O ecrã Wi-Fi mostra também as redes que a ponte vê e o estado "Wi-Fi da ponte"; o cartão da ponte no TacoGuard mostra o Wi-Fi dela. Depois de cada atualização do GuardBox, a ponte atualiza-se sozinha.
- **v0.6.0** – **ponte Bluetooth do tacógrafo e acertos do painel.**
  - Ligação à ESP32 da ponte (GPIO28/29) e cartão **"Tacógrafo por Bluetooth"** na tela TacoGuard, com teclado para o PIN (ver "Ponte para o tacógrafo").
  - Velocidade sempre **centrada no arco**, também com 3 algarismos (100 km/h ou mais).
  - Cartão TacoGuard do painel mais curto ("Condução • 4h10"), para o tempo que ainda pode conduzir não ficar cortado.
- **v0.5.0** – **o GuardBox completo: som, cartão SD, TacoGuard e SpeedGuard.**
  - **Som** pelo alto-falante da placa (codec ES8311 + amplificador): o bipe do TacoGuard/SpeedGuard e as **vozes gravadas** do cartão SD. Nas Configurações: **Avisos** Voz / Bipe / Mudo, **Voz** Feminina / Masculina, **Volume** com botão Testar.
  - **Velocidade excedida com som**: voz/bipe no início da contagem, "faltam vinte segundos", bipe intermitente nos últimos 20 s, "tempo excedido" no fim (conta como infração no TacoGuard).
  - **Cartão microSD**: base de radares e parks, vozes e os seus parks.
  - **TacoGuard** (cartão no painel → tela TacoGuard): Iniciar / Encerrar / Reabrir jornada (com confirmação); condução automática pelo GPS; ao parar entra logo em **martelo** e aparece o cartão **Pausa / Martelo / Carga**; pausa de 45 min (ou 15 + 30) recomeça as 4h30; **quanto ainda pode conduzir** (o menor entre 4h30, limite do dia 9 h/10 h e fim da amplitude 13 h/15 h); km do dia; semana (56 h) e duas semanas (90 h); infrações; últimas jornadas. Avisos falados: 15 min antes da pausa, hora da pausa, condução diária excedida, 30 min para o fim da amplitude, pausa completa. A andar com a jornada fechada pergunta se quer iniciar (nunca abre sozinha). Se a placa desligar (ignição), o tempo desligado conta como a atividade em que estava (condução passa a pausa).
  - **SpeedGuard** (cartão no painel → tela SpeedGuard): avisos de radar a 1000/800/500/400/300/100 m, só na via e no sentido em que vai, com o tipo e o limite falados no 1.º aviso e faixa no topo da tela com a distância e a placa do limite; radares fixos, de semáforo e de velocidade média da base do SpeedGuard; radares móveis e avisos (Polícia, Acidente, Fila, Obra, Perigo) da comunidade (o mesmo Firebase do app).
  - **Reportar** radar fixo, móvel, velocidade média ou semáforo (com o limite já pronto, 50–130) e avisos — partilhados com o app SpeedGuard quando houver Wi-Fi (ficam guardados até lá). Radar móvel com mais de 48 h: "Ainda está lá?" Sim / Não.
  - **Parks**: lista dos parks à frente, no seu sentido, com a distância; **+ Adicionar park aqui** (nome, Park/Posto/Área, duche/seguro/restaurante), guardado no cartão e partilhado com o app.
  - Tela **Base**: quantos radares/avisos/parks estão carregados, reportes à espera de Wi-Fi e a pasta das vozes.
- **v0.4.2** – **procura de Wi-Fi mais robusta.** A 1.ª procura usa a configuração do próprio ESP32-C6 (evita diferenças entre o ESP-Hosted 2.11 do P4 e o programa v2.3.2 que vem no C6); se não vir nenhuma rede, repete sozinha em modo ativo (todos os canais, redes ocultas incluídas) e depois em modo passivo. País definido para Portugal (canais 1–13). Se mesmo assim der 0 redes, o ecrã avisa: o C6 só vê redes de **2,4 GHz** — o hotspot do celular tem de estar em 2,4 GHz.
- **v0.4.1** – diagnóstico do Wi-Fi no próprio ecrã (linha amarela na tela Wi-Fi): versão do programa do ESP32-C6, erros do arranque do Wi-Fi e resultado da última procura de redes.
- **v0.4.0** – **Wi-Fi e atualização automática.** Menu de configurações com lista que rola: limite do caminhão, **contagem do aviso** (10 s a 5 min), brilho, **fuso horário** (Portugal/UK, Europa Central, Europa Leste, **Brasil** UTC−3 sem horário de verão), **Wi-Fi** (procura redes, teclado no ecrã para a palavra-passe, guarda a rede e volta a ligar sozinho) e **atualização automática**: com Wi-Fi, vê a última versão publicada em Releases do GitHub ao ligar e de 6 em 6 h; se for mais nova, pergunta no ecrã (só com o camião parado) e só instala depois de tocar em **Atualizar**. Se a versão nova não arrancar, o GuardBox volta sozinho à anterior (rollback). Wi-Fi pelo ESP32-C6 com ESP-Hosted 2.11 por SDIO (o C6 da placa traz o programa ESP-Hosted v2.3.2).
- **v0.3.1** – **menu de configurações** (botão de engrenagem no painel): limite do caminhão (60–130 km/h, botões − e +), brilho da tela (10–100 %) e fuso horário (Portugal/UK, Europa Central, Europa Leste; horário de verão automático). Fica tudo guardado na memória (NVS) e é reposto ao ligar. Toque: sem pino de reset (placa v3.x) e o terminal USB regista as coordenadas de cada toque.
- **v0.3.0** – GPS: se não responder com os pinos normais, tenta sozinho com TX/RX trocados (fios T e R soldados ao contrário funcionam na mesma) e avisa no terminal USB.
- **v0.2.9** – GPS: procura sozinho a velocidade do módulo (9600, 115200, 38400, 57600, 230400, 4800) antes de o configurar para 115200, e escreve no terminal USB quantos bytes e frases válidas chegam (0 bytes = sem energia ou TX/RX trocados). Cartão do GPS sem texto sobreposto ("Sem dados – ver o cabo INPUT").
- **v0.2.8** – **ecrã a funcionar na placa v3.2** (desde a 0.2.7). Cores corrigidas: envia MADCTL (0x00) e COLMOD (0x55, RGB565) ao painel ST7701S antes da sequência do fabricante, como o firmware de fábrica; sem isso os tons escuros apareciam claros/azulados.
- **v0.2.7** – corrige o `abort()` ao ligar o ecrã: o barramento DSI passa a usar a fonte de relógio escolhida pelo driver (`phy_clk_src = 0`); o valor antigo `MIPI_DSI_PHY_CLK_SRC_DEFAULT` não é válido no chip P4 v3.x.
- **v0.2.6** – compilado com **ESP-IDF 5.5.4** (a mesma versão do firmware de fábrica). Com a 5.5.2 o programa parava ao ligar o ecrã: `abort()` dentro de `esp_lcd_new_dsi_bus` (`_mipi_dsi_ll_set_phy_pllref_clock_source`, `mipi_dsi_ll.h:218`), porque essa versão não suporta a fonte de relógio do DSI no chip P4 v3.x.
- **v0.2.5** – arranque e ecrã alinhados com o firmware de fábrica oficial da Guition para a placa v3.x (repositório guitionofficial/P4-series, ESP-IDF 5.5): PSRAM a 200 MHz com funções experimentais ligadas, código a correr da PSRAM (XIP), cache L2 de 256 KB, flash em QIO, DSI a 750 Mbps e relógio do ecrã a 28 MHz. Espera no arranque reduzida para 3 s.
- **v0.2.4** – novo programa de diagnóstico `teste-luz` (pasta `teste-luz/`, publicado como `teste-luz.bin`): sem PSRAM e sem ecrã, só pisca a luz de fundo (GPIO23) de 1 em 1 s e escreve no terminal USB. Grava-se no endereço 0x0, como o GuardBox.
- **v0.2.3** – diagnóstico: luz de fundo acesa logo no arranque; espera 20 s antes de ligar a tela; a cada 2 s escreve no terminal série USB "vivo Ns | passo: …" com a etapa atual do arranque (mostra onde a tela trava).
- **v0.2.2** – diagnóstico: espera 8 s no arranque (com contagem no terminal série USB) antes de ligar a tela.
- **v0.2.1** – compilado para o chip ESP32-P4 **revisão v3.x** (a placa recebida é v3.2; a 0.2.0 só arrancava em chips v0.x/v1.x); ESP-IDF 5.5.2.
  - Código da tela baseado em [ultramcu/guition-jc4880p4-bsp](https://github.com/ultramcu/guition-jc4880p4-bsp) (licença MIT, ver `main/LICENSE-board_p4.txt`).

## Cartão microSD

- Formatar em **FAT32**.
- Descarregar **guardbox-cartao-sd.zip** em Releases (versão "Base para o cartão SD", atualizada toda segunda-feira) e descompactar na **raiz** do cartão: fica a pasta `sg/` com a base de radares e parks do SpeedGuard.
- Copiar também a pasta **GuardBox_vozes** (criada no PC com `tools/gerar_vozes.bat`) para a raiz do cartão. Sem ela os avisos tocam só o bipe.
- O cartão não é obrigatório: a base da Europa vem dentro do programa (`tools/gerar_base.py` cria-a em cada compilação, a partir do ramo `data` do SpeedGuard). Se o cartão tiver a pasta `sg/`, usa-se a do cartão. Fora da Europa, o GuardBox descarrega pela internet os pedaços perto de onde está e guarda-os no cartão, se houver.
- Os seus parks ficam em `gb/meus_parks.txt`.

## Próximas etapas

1. ~~Tela (LVGL) com a velocidade grande e os satélites~~ (feito na 0.2.0)
2. ~~TacoGuard: martelo ao parar, 4h30, 9/10 h, amplitude 13/15 h, aviso de 90 km/h com bipe~~ (feito na 0.5.0)
3. ~~SpeedGuard: base de radares e parks no cartão SD, avisos a 1000/800/500/400/300/100 m~~ (feito na 0.5.0)
4. ~~Sincronização com o Firebase do SpeedGuard (reportes, avisos e parks)~~ (feito na 0.5.0; precisa do Wi-Fi a funcionar)
5. Wi-Fi do ESP32-C6 (a procura não vê redes; ver v0.4.2; o conector de antena IPEX do módulo está vazio). ~~Contorno: internet pelo Wi-Fi da ponte~~ (feito na 0.7.0)
6. Ponte Bluetooth com o tacógrafo VDO (ESP32-WROOM-32D): ~~procura, emparelhamento, dados do motorista 1 por BLE~~ (feito na 0.8.3 / ponte 0.3.0, falta o teste no camião); depois usar a atividade do tacógrafo nas contas do TacoGuard (em vez do GPS)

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

- A **primeira gravação** é pelo cabo USB-C, **sem computador**: app **ESPFlash** no celular Android (Play Store), cabo USB-C ↔ USB-C, arquivo `guardbox-completo.bin` no endereço `0x0`. Também dá com um computador (ESP Web Tool no Chrome/Edge).
- Se o app não encontrar a placa num conector USB-C, experimentar o outro (a placa tem dois: Full Speed e High Speed).
- Depois, a placa liga ao **hotspot do celular**, consulta a versão mais recente em **Releases** do GitHub e, se houver versão nova, pergunta na tela antes de instalar (`guardbox.bin`).
- Cada envio para `main` com versão nova em `main/main.c` (`GUARDBOX_VERSION`) gera uma Release automaticamente.
- A ESP32 da ponte atualiza-se sozinha 90 s depois de o GuardBox arrancar (`guardbox-ponte.bin`, pelo Wi-Fi dela). A primeira gravação é pelo micro-USB (`guardbox-ponte-completo.bin`); se a ponte continuar na 0.2.0 depois de atualizar o GuardBox, gravar a 0.3.0 pelo micro-USB.
- Sem Wi-Fi próprio, a placa descarrega a versão nova pela ponte.

## Compilar

O GitHub compila sozinho a cada envio (aba **Actions** → artefato `guardbox-firmware`).
`guardbox-completo.bin` grava-se de uma vez no endereço `0x0` (ex.: ESP Web Flasher no Chrome, pelo USB-C).

Localmente: ESP-IDF v5.5 → `idf.py set-target esp32p4 && idf.py build flash monitor`.
