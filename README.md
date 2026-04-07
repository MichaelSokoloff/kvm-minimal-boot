# KVM Minimal Boot Example

Минимальный пример запуска x86-гостя в Linux через KVM API без использования QEMU.
Демонстрирует работу с '/dev/kvm', 'kvm_run', VM-exit и эмуляцию I/O-порта отладки SeaBIOS.

## Предварительные требования
- Linux x86_64 с включённым модулем 'kvm_intel' или 'kvm_amd'
- Права на '/dev/kvm' (группа 'kvm' или 'sudo')
- Пакет 'seabios' (обычно '/usr/share/seabios/bios-256k.bin')

## Сборка и запуск

make
sudo ./kvm-minimal
