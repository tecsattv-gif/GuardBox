# GuardBox - gera as frases de voz em português do Brasil com as vozes do Windows
# Uso: clique duas vezes em gerar_vozes.bat (na mesma pasta deste arquivo).
# Resultado: pasta "GuardBox_vozes" e arquivo "GuardBox_vozes.zip" na Área de Trabalho.

$ErrorActionPreference = "Stop"
$frases = @(
    @("atencao_velocidade", "Atenção. Velocidade acima do limite."),
    @("faltam_20_segundos", "Faltam vinte segundos."),
    @("tempo_excedido", "Velocidade excedida. Tempo excedido."),
    @("radar_fixo", "Radar fixo"),
    @("radar_movel", "Radar móvel"),
    @("velocidade_media", "Radar de velocidade média"),
    @("semaforo", "Radar de semáforo"),
    @("pedagio", "Pedágio eletrônico"),
    @("a_1000_metros", "a mil metros."),
    @("a_800_metros", "a oitocentos metros."),
    @("a_500_metros", "a quinhentos metros."),
    @("a_400_metros", "a quatrocentos metros."),
    @("a_300_metros", "a trezentos metros."),
    @("a_100_metros", "a cem metros."),
    @("radar_agora", "Radar!"),
    @("limite_30", "Limite trinta."),
    @("limite_40", "Limite quarenta."),
    @("limite_50", "Limite cinquenta."),
    @("limite_60", "Limite sessenta."),
    @("limite_70", "Limite setenta."),
    @("limite_80", "Limite oitenta."),
    @("limite_90", "Limite noventa."),
    @("limite_100", "Limite cem."),
    @("limite_110", "Limite cento e dez."),
    @("limite_120", "Limite cento e vinte."),
    @("limite_130", "Limite cento e trinta."),
    @("caminhao_parado", "Caminhão parado. Pausa, martelo ou carga?"),
    @("pausa_completa", "Pausa completa. Pode seguir viagem."),
    @("pausa_em_15_minutos", "Faltam quinze minutos para a pausa obrigatória."),
    @("pausa_agora", "Hora da pausa obrigatória."),
    @("conducao_excedida", "Atenção. Tempo de condução excedido."),
    @("fim_jornada_30_minutos", "Faltam trinta minutos para o fim da jornada."),
    @("radar_ainda_la", "Radar móvel. Ainda está lá?"),
    @("reporte_enviado", "Reporte enviado. Obrigado."),
    @("park_guardado", "Park guardado."),
    @("policia", "Atenção. Polícia à frente."),
    @("acidente", "Atenção. Acidente à frente."),
    @("fila", "Atenção. Fila à frente."),
    @("obra", "Atenção. Obras à frente."),
    @("perigo", "Atenção. Perigo à frente."),
    @("avisos_voz_ligados", "Avisos por voz ligados."),
    @("gps_sem_sinal", "Sem sinal de GPS."),
    @("gps_ok", "GPS pronto."),
    @("nova_versao", "Nova versão disponível.")
)

$desk = [Environment]::GetFolderPath("Desktop")
$out  = Join-Path $desk "GuardBox_vozes"
New-Item -ItemType Directory -Force -Path $out | Out-Null
$log = Join-Path $out "vozes.txt"
"GuardBox - vozes pt-BR - $(Get-Date)" | Out-File $log -Encoding utf8

function Safe($s) { ($s -replace '[^A-Za-z0-9]+','_').Trim('_') }

$feitas = 0

# 1) Vozes modernas do Windows (OneCore: Maria, Daniel, Francisca...)
try {
    Add-Type -AssemblyName System.Runtime.WindowsRuntime
    $null = [Windows.Media.SpeechSynthesis.SpeechSynthesizer, Windows.Media.SpeechSynthesis, ContentType = WindowsRuntime]
    $null = [Windows.Storage.Streams.DataReader, Windows.Storage.Streams, ContentType = WindowsRuntime]
    $asTask = ([System.WindowsRuntimeSystemExtensions].GetMethods() | Where-Object {
        $_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1 -and $_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1' })[0]
    function Await($op, [Type]$t) { $task = $asTask.MakeGenericMethod($t).Invoke($null, @($op)); $task.Wait(-1) | Out-Null; $task.Result }

    $voices = [Windows.Media.SpeechSynthesis.SpeechSynthesizer]::AllVoices | Where-Object { $_.Language -eq 'pt-BR' }
    foreach ($v in $voices) {
        $gen = if ("$($v.Gender)" -eq "Male") { "masculina" } else { "feminina" }
        $dir = Join-Path $out ("{0}_{1}" -f $gen, (Safe $v.DisplayName))
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        "WinRT: $($v.DisplayName) ($($v.Gender)) -> $dir" | Out-File $log -Append -Encoding utf8
        Write-Host "Voz: $($v.DisplayName) ($gen)"
        $s = New-Object Windows.Media.SpeechSynthesis.SpeechSynthesizer
        $s.Voice = $v
        foreach ($f in $frases) {
            $stream = Await ($s.SynthesizeTextToStreamAsync($f[1])) ([Windows.Media.SpeechSynthesis.SpeechSynthesisStream])
            $size = [uint32]$stream.Size
            $reader = New-Object Windows.Storage.Streams.DataReader($stream.GetInputStreamAt(0))
            $null = Await ($reader.LoadAsync($size)) ([uint32])
            $bytes = New-Object byte[] $size
            $reader.ReadBytes($bytes)
            [IO.File]::WriteAllBytes((Join-Path $dir ($f[0] + ".wav")), $bytes)
            $feitas++
        }
    }
} catch { "WinRT falhou: $_" | Out-File $log -Append -Encoding utf8; Write-Host "Vozes modernas indisponíveis: $_" }

# 2) Vozes clássicas (SAPI), caso existam vozes pt-BR que não apareceram acima
try {
    Add-Type -AssemblyName System.Speech
    $sapi = New-Object System.Speech.Synthesis.SpeechSynthesizer
    foreach ($iv in $sapi.GetInstalledVoices()) {
        $vi = $iv.VoiceInfo
        if ($vi.Culture.Name -ne 'pt-BR') { continue }
        $gen = if ("$($vi.Gender)" -eq "Male") { "masculina" } else { "feminina" }
        $dir = Join-Path $out ("{0}_{1}" -f $gen, (Safe $vi.Name))
        if (Test-Path $dir) { continue }
        New-Item -ItemType Directory -Force -Path $dir | Out-Null
        "SAPI: $($vi.Name) ($($vi.Gender)) -> $dir" | Out-File $log -Append -Encoding utf8
        Write-Host "Voz: $($vi.Name) ($gen)"
        $sapi.SelectVoice($vi.Name)
        $fmt = New-Object System.Speech.AudioFormat.SpeechAudioFormatInfo(22050, [System.Speech.AudioFormat.AudioBitsPerSample]::Sixteen, [System.Speech.AudioFormat.AudioChannel]::Mono)
        foreach ($f in $frases) {
            $sapi.SetOutputToWaveFile((Join-Path $dir ($f[0] + ".wav")), $fmt)
            $sapi.Speak($f[1])
            $feitas++
        }
        $sapi.SetOutputToNull()
    }
} catch { "SAPI falhou: $_" | Out-File $log -Append -Encoding utf8 }

"Frases gravadas: $feitas" | Out-File $log -Append -Encoding utf8
if ($feitas -eq 0) {
    Write-Host ""
    Write-Host "Nenhuma voz em português do Brasil encontrada."
    Write-Host "Instale em: Configurações > Hora e idioma > Fala > Adicionar vozes > Português (Brasil)"
} else {
    $zip = Join-Path $desk "GuardBox_vozes.zip"
    if (Test-Path $zip) { Remove-Item $zip }
    Compress-Archive -Path (Join-Path $out "*") -DestinationPath $zip
    Write-Host ""
    Write-Host "Pronto: $feitas arquivos. Envie ao Claude o arquivo GuardBox_vozes.zip da Área de Trabalho."
}
