/*
 * Copyright (C) 2024 Sebastiano-Florin Bonta
 *
 * This file is part of BontaOS.
 *
 * BontaOS is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * BontaOS is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with BontaOS.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "system_fonts.h"

static CONST HII_CHARACTERS *Characters;

STATUS API SystemFontsInit(IN CONST HII_CHARACTERS *HiiCharaters)
{
    Characters = HiiCharaters;
    return E_OK;
}

STATUS API SystemFontsGetBitmap(IN CONST CHAR16 Character, OUT HII_LETTER_BITMAP **LetterBitmap)
{
    if (Character < 255)
    {
        *LetterBitmap = (HII_LETTER_BITMAP *)&Characters->Letters[Character];
    }
    else
    {
        *LetterBitmap = (HII_LETTER_BITMAP *)&Characters->Letters[u' '];
    }
    return E_OK;
}
