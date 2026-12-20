# Web rádio por Bluetooth no rádio do caminhão

Programa à parte, só para a **ESP32-WROOM-32D**. Baixa uma web rádio pelo hotspot do celular e manda o som por Bluetooth (A2DP) ao rádio do caminhão, como se fosse um telefone. Não faz parte das versões publicadas do GuardBox.

- **Rádios:** as da lista do app **WebRádio** (Firebase, projeto WebRadio001), a mesma da sincronização entre celulares. Troca-se de rádio com **▶|** (próxima) e **|◀** (anterior) no rádio do caminhão, ou com um toque curto no botão **BOOT** da placa (próxima). A placa lembra a última rádio.
- **Código da lista:** no app, Configurações > Geral > Sincronizar celulares. Na placa: campo "Código da lista" na página de configuração, ou na consola `codigo` seguido do código (com ou sem traços) e depois `atualizar`.
- **Quando atualiza:** a lista baixa sempre que a placa liga (espera até 20 s pelo hotspot, antes de ligar o Bluetooth). Sem internet, usa a última lista guardada. Na consola, `atualizar` baixa de novo.
- **Endereços:** a placa só toca `http://`. Rádios `https://` são tentadas por `http://` no mesmo endereço; se o servidor não aceitar, a rádio é saltada (depois de 2 tentativas) e passa à seguinte no sentido em que se carregou. Rádios HLS (`.m3u8`) ficam de fora da lista. Listas `.pls` / `.m3u` são abertas e toca o primeiro endereço.
- **Visor do rádio do caminhão:** título = nome da rádio; artista = música que está a tocar (quando a rádio envia o nome, metadados ICY). Muda sozinho ao trocar de rádio ou de música.
- **Limites:** até 40 rádios; endereços até 199 letras.
- **Sem código:** toca uma só rádio, a da configuração (de fábrica Studio Souto Sertanejo Raiz).
- **Gravar:** `radio-caminhao-teste.bin` no endereço `0x0`. Apaga o programa da ponte (que se pode gravar de novo).
- **Configurar:** Wi-Fi `GuardBox-Radio`, senha `guardbox1`, página `http://192.168.4.1`. Para voltar à configuração: botão **BOOT** durante 3 s com a placa a funcionar.
- **Configurar pelo cabo (sem a página):** na consola a 115200, uma linha de cada vez: `rede NOME`, `senha SENHA`, `ligar`. Também `radio http://...`, `esquecer` (rádio do caminhão) e `estado`.
- **Consola, Bluetooth:** `aparelho NOME` (esquece o atual e reinicia a procurar esse nome), `bt NÚMERO` (liga ao aparelho visto com esse número), `esquecer`.
- **Consola, lista do app:** `codigo` + código, `atualizar` (reinicia e baixa a lista), `lista` (rádios guardadas com o número), `tocar N`, `proxima`, `anterior`, `avrcp` (pedidos do rádio do caminhão).
- **Emparelhar:** aparece como **GuardBox Radio**; PIN `0000` se o rádio pedir.
- **Escolher o Wi-Fi pela página:** o botão **🔍 Buscar redes Wi-Fi** procura as redes à volta (uns 3 s) e mostra-as do sinal mais forte para o mais fraco, com 🔒 nas que têm senha. Tocar numa rede põe o nome no campo e passa para a senha. Só aparecem redes de 2,4 GHz.
- **Trocar de aparelho Bluetooth pela página:** na parte **Bluetooth** aparece a que aparelho está ligada. Marcar **Esquecer este e ligar a outro**, escrever uma parte do nome do aparelho novo (ex.: `JBL`; a lista mostra os vistos na última procura) e guardar. A placa reinicia, apaga os emparelhamentos antigos, procura e liga ao aparelho com esse nome. Nome vazio = volta a procurar o rádio Pioneer. O aparelho tem de estar em modo de emparelhar. Na consola: `aparelho NOME` (ou só `aparelho` para o Pioneer).
- **Bipes no rádio do caminhão:** 1 = sem Wi-Fi, 2 = a rádio não responde, 3 = falta memória para o formato do som.
- **Formatos:** MP3 precisa de ~42 kB livres; AAC/AAC+ de ~75 kB. O registo série (115200) mostra a memória livre e os cortes de 5 em 5 s.

**0.2.7:** botão **Buscar redes Wi-Fi** na página de configuração (rota `/redes`, busca curta em cada canal para a rede GuardBox-Radio não cair), lista com sinal e cadeado, toque para escolher.

**0.2.6:** escolha do aparelho Bluetooth na página de configuração (esquecer o atual e ligar a outro pelo nome) e comando `aparelho` na consola. O nome escolhido, o do aparelho ligado e os vistos ficam em chaves à parte (`bt_nome`, `bt_atual`, `bt_vistos`), por isso a atualização não apaga o Wi-Fi guardado. Compilar sem acesso ao registo de componentes: copiar `esp_audio_codec` 2.4.1 de github.com/espressif/esp-adf-libs para `components/` e compilar com `IDF_COMPONENT_MANAGER=0`.

**0.2.5:** o comando `avrcp` mostrou `[30 10(3) 11 30]`: o Pioneer pergunta que avisos a placa dá (10(3)), a resposta vinha vazia e por isso nunca pedia o título. O ESP-IDF só deixava dar avisos de volume; o patch passa a permitir "faixa nova" e "estado de reprodução" e a enviá-los.

**0.2.4:** a 0.2.1 gastava memória demais com rádios de 120 kbps: ao fim de 2 min o Bluetooth ficava sem memória ("malloc failed", som a falhar). Janela TCP 8640 (entre a 0.2.0 e a 0.2.1). Comando `avrcp` na consola: mostra tudo o que o rádio do caminhão pediu desde que ligou (10(n) = capacidades, 31(n) = avisos, 20 = título, 30 = estado), para descobrir porque o Pioneer mostra "NO TITLE".

**0.2.3:** o Pioneer mostrava "NO TITLE": pedia GetPlayStatus (0x30) e ListPlayerAppAttr (0x11), e com a recusa do 0x11 não chegava a pedir o título. Agora responde ao 0x11 (lista vazia) e ao InformDisplayCharset; o registo série mostra "avrcp: o radio pediu 0x.." e "o rádio pediu avisos do tipo ..".

**0.2.2:** nome da rádio e da música no visor do rádio do caminhão. O ESP-IDF recusava os pedidos de título do rádio (AVRCP GetElementAttributes e GetPlayStatus); `patches/bt-avrc-titulo.patch` responde com os textos que o programa escreve, e a placa avisa "faixa nova" ao trocar de rádio ou de música. A placa pede os metadados ICY às rádios e tira-os do som. AAC abre com 72 kB livres (antes 78 kB, que falhava à primeira depois de baixar a lista).

**0.2.1:** rádios de 115-128 kbps no Brasil cortavam (a reserva esvaziava: a ESP32 pedia poucos dados de cada vez e os servidores estão longe). A janela TCP passou de 5760 para 11520 bytes. Gasta um pouco mais de memória quando chegam muitos dados juntos; testar se não falta memória (mín. no registo série). Solução de fundo: ESP32-WROVER (com PSRAM).

**0.2.0:** lista de rádios do app WebRádio (Firebase) e troca de rádio pelos botões ▶| |◀ do rádio do caminhão (AVRCP), sem desligar o Bluetooth. A lista baixa por ligação segura (https) só ao arrancar, antes do Bluetooth; fica guardada nas definições. Rádios https tentadas por http; as que não abrem são saltadas. Listas .pls/.m3u. Botão BOOT: toque curto = próxima rádio. Compilado com esp_audio_codec 2.4.1.

**0.1.5:** memória para rádios AAC/AAC+: o Bluetooth só reserva as partes que usa (menos ~28 kB fixos) e a reserva da rádio é criada depois do descodificador. Testado em simulação com AAC-LC 64 kbps; falta confirmar na placa com AAC+. Continua só com `http://`.

**0.1.4:** o som cortava por falta de memória. O Bluetooth do ESP-IDF reservava 4112 bytes por pacote de som; com `patches/bt-a2dp-memoria.patch` (aplicar com `git apply` na pasta do ESP-IDF 5.5.4 antes de compilar, junto com `patches/bt-avrc-titulo.patch` a partir da 0.2.2) reserva só o tamanho do pacote. O som vai a 240 kbps em vez de 328, para deixar antena ao Wi-Fi. As definições passaram para `0x200000`: gravar o arquivo completo em `0x0` já não apaga o Wi-Fi nem o emparelhamento (ao passar para esta versão é preciso configurar uma última vez).

**0.1.3:** procura e liga ao rádio do caminhão. O Pioneer SPH-20DAB não procura aparelhos: espera que o telefone o escolha e pede **Y** para confirmar o código. A ESP32 liga sozinha ao Pioneer mais próximo; outro aparelho escolhe-se na consola com `bt NÚMERO`. Para atualizar sem perder o Wi-Fi guardado, gravar só o programa no endereço `0x10000`.

**0.1.2:** configuração pela consola, porque a página ainda dá "ligação reposta" na placa (causa por apurar; no simulador abre). A página regista agora cada ligação na consola.

**0.1.1:** a página de configuração dava "ligação reposta"; agora o Bluetooth fica desligado enquanto se configura e a página aceita pedidos maiores do navegador. O emparelhamento faz-se sempre pelo menu do rádio do caminhão.

Testado em simulação (QEMU) com MP3 128 kbps e AAC 64 kbps: só a parte da internet e do som. O Wi-Fi, o Bluetooth e a memória livre com os dois ligados só se confirmam na placa.
