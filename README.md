# grain

Lluvia urbana nocturna ASCII en **C puro** con **TrueColor (24-bit)** y paleta **Gruvbox Material** (`#282828`), sin dependencias externas ni flags.

![grain](assets/preview.png)

## Qué incluye

- Lluvia diagonal animada y ondas en los charcos del suelo.
- Nubes de tormenta y relámpagos ocasionales con rayo en zigzag.
- *Skyline* con ventanas iluminadas (`yellow`, `orange`, `purple`, `blue`) y farolas cálidas con reflejo en el asfalto mojado.

## Compilar e instalar

```bash
make
make install   # instala en ~/.local/bin/grain
```

## Uso

```bash
grain
```

## Controles en vivo

- `l`: provocar relámpago
- `Space` / `p`: pausar / reanudar
- `r`: regenerar escena
- `q` / `Esc` / `Ctrl+C`: salir
