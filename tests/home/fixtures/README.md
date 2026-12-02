The three PNGs are lossless crops from the upstream home-harvest regression. The test reconstructs the relevant pixels on the original 1920 × 1080 canvas. [Reference tests](https://github.com/longer-sausage/ok-ap/blob/10da24a4fef70eb3fb0861b6f414064fdec557db/tests/test_home_daily_task.py)

| Fixture | Original recording |
| --- | --- |
| `home.png` | [Home with both harvest badges](https://github.com/longer-sausage/ok-ap/blob/10da24a4fef70eb3fb0861b6f414064fdec557db/ok_templates/screenshot_20261127_220754.png) |
| `result.png` | [Harvest results and close button](https://github.com/longer-sausage/ok-ap/blob/10da24a4fef70eb3fb0861b6f414064fdec557db/ok_templates/screenshot_20260920_180007.png) |
| `levelup.png` | [Level-up overlay](https://github.com/longer-sausage/ok-ap/blob/10da24a4fef70eb3fb0861b6f414064fdec557db/ok_templates/screenshot_20261127_225433.png) |

Each 121 × 309 atlas stacks the ribbon search area, medal, close-button search area, home indicator, building badge and ranch badge. The same six source rectangles are retained for each recording so that a valid marker on one screen also has recorded negative examples on the other two. Their original positions and dimensions are declared in `tiles` in [the native regression](../harvest_test.cpp). Padding to the right of a tile is black.
