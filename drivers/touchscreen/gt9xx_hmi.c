// SPDX-License-Identifier: GPL-2.0
// gt9xx_hmi.c - HMI peripheral driver for i.MX6ULL (Linux 4.9.88)

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/i2c.h>
#include <linux/input.h>
#include <linux/input/mt.h>
#include <linux/interrupt.h>
#include <linux/gpio.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/delay.h>
#include <linux/slab.h>
#include <linux/mutex.h>
#include <linux/string.h>

#define GT9XX_HMI_NAME		"gt9xx_hmi"
#define GT9XX_MAX_TOUCH		5
#define GT9XX_MAX_SLOTS		16

#define GT9XX_REG_VERSION	0x8140
#define GT9XX_REG_STATUS	0x814E
#define GT9XX_REG_POINTS	0x814F
#define GT9XX_POINT_SIZE	8
#define GT9XX_STATUS_READY	0x80

struct gt9xx_hmi {
	struct i2c_client *client;
	struct input_dev *input;
	struct mutex lock;
	int irq_gpio;
	int rst_gpio;
	int irq;
	u32 max_touch_id;
	u32 max_x;
	u32 max_y;
};

static int gt9xx_hmi_i2c_read(struct gt9xx_hmi *ts, u16 reg, u8 *data, int len)
{
	struct i2c_client *client = ts->client;
	struct i2c_msg msgs[2];
	u8 addr[2];
	int ret;

	addr[0] = reg >> 8;
	addr[1] = reg & 0xff;

	msgs[0].addr = client->addr;
	msgs[0].flags = 0;
	msgs[0].len = 2;
	msgs[0].buf = addr;

	msgs[1].addr = client->addr;
	msgs[1].flags = I2C_M_RD;
	msgs[1].len = len;
	msgs[1].buf = data;

	ret = i2c_transfer(client->adapter, msgs, 2);
	if (ret != 2)
		return ret < 0 ? ret : -EIO;

	return 0;
}

static int gt9xx_hmi_i2c_write(struct gt9xx_hmi *ts, u16 reg, u8 val)
{
	struct i2c_client *client = ts->client;
	struct i2c_msg msg;
	u8 buf[3];
	int ret;

	buf[0] = reg >> 8;
	buf[1] = reg & 0xff;
	buf[2] = val;

	msg.addr = client->addr;
	msg.flags = 0;
	msg.len = 3;
	msg.buf = buf;

	ret = i2c_transfer(client->adapter, &msg, 1);
	if (ret != 1)
		return ret < 0 ? ret : -EIO;

	return 0;
}

static void gt9xx_hmi_reset(struct gt9xx_hmi *ts)
{

	if (gpio_is_valid(ts->irq_gpio))
		gpio_direction_output(ts->irq_gpio, 0);

	if (gpio_is_valid(ts->rst_gpio)) {
		gpio_direction_output(ts->rst_gpio, 0);
		usleep_range(20000, 20100);
		gpio_direction_output(ts->rst_gpio, 1);
		usleep_range(6000, 7000);
	}

	if (gpio_is_valid(ts->irq_gpio))
		gpio_direction_input(ts->irq_gpio);

	usleep_range(50000, 51000);
}

static int gt9xx_hmi_input_init(struct gt9xx_hmi *ts)
{
	struct device *dev = &ts->client->dev;
	struct input_dev *input;
	int ret;

	input = devm_input_allocate_device(dev);
	if (!input)
		return -ENOMEM;

	input->name = "gt9xx_hmi";
	input->phys = "gt9xx_hmi/input0";
	input->id.bustype = BUS_I2C;
	input->dev.parent = dev;

	input_set_capability(input, EV_KEY, BTN_TOUCH);

	input_set_abs_params(input, ABS_X, 0, ts->max_x - 1, 0, 0);
	input_set_abs_params(input, ABS_Y, 0, ts->max_y - 1, 0, 0);
	input_set_abs_params(input, ABS_PRESSURE, 0, 255, 0, 0);

	input_set_abs_params(input, ABS_MT_POSITION_X, 0, ts->max_x - 1, 0, 0);
	input_set_abs_params(input, ABS_MT_POSITION_Y, 0, ts->max_y - 1, 0, 0);
	input_set_abs_params(input, ABS_MT_TOUCH_MAJOR, 0, 255, 0, 0);
	input_set_abs_params(input, ABS_MT_PRESSURE, 0, 255, 0, 0);

	ret = input_mt_init_slots(input, GT9XX_MAX_SLOTS,
				  INPUT_MT_DIRECT | INPUT_MT_DROP_UNUSED);
	if (ret) {
		dev_err(dev, "failed to init mt slots: %d\n", ret);
		return ret;
	}

	ts->input = input;

	ret = input_register_device(input);
	if (ret) {
		dev_err(dev, "failed to register input device: %d\n", ret);
		return ret;
	}

	return 0;
}

static void gt9xx_hmi_read_points(struct gt9xx_hmi *ts)
{
	struct i2c_client *client = ts->client;
	struct input_dev *input = ts->input;
	u8 buf[GT9XX_POINT_SIZE * GT9XX_MAX_TOUCH];
	u8 status;
	int i, touch_num, ret;

	ret = gt9xx_hmi_i2c_read(ts, GT9XX_REG_STATUS, &status, 1);
	if (ret) {
		dev_err_ratelimited(&client->dev, "read status failed: %d\n", ret);
		return;
	}

	if (!(status & GT9XX_STATUS_READY))
		return;

	touch_num = status & 0x0f;
	if (touch_num > (int)ts->max_touch_id)
		touch_num = (int)ts->max_touch_id;

	if (touch_num > 0) {
		ret = gt9xx_hmi_i2c_read(ts, GT9XX_REG_POINTS, buf,
					 touch_num * GT9XX_POINT_SIZE);
		if (ret) {
			dev_err_ratelimited(&client->dev,
					    "read points failed: %d\n", ret);
			goto out_clear_status;
		}

		for (i = 0; i < touch_num; i++) {
			u8 *p = &buf[i * GT9XX_POINT_SIZE];
			int id = p[0] & 0x0f;
			int x = ((p[2] & 0x0f) << 8) | p[1];
			int y = ((p[4] & 0x0f) << 8) | p[3];
			int w = ((p[6] & 0x0f) << 8) | p[5];

			if (id >= GT9XX_MAX_SLOTS)
				continue;

			input_mt_slot(input, id);
			input_mt_report_slot_state(input, MT_TOOL_FINGER, true);
			input_report_abs(input, ABS_MT_POSITION_X, x);
			input_report_abs(input, ABS_MT_POSITION_Y, y);
			input_report_abs(input, ABS_MT_TOUCH_MAJOR, w);
			input_report_abs(input, ABS_MT_PRESSURE, p[7]);
			input_report_abs(input, ABS_PRESSURE, p[7]);
		}
	}

	input_mt_sync_frame(input);
	input_sync(input);

out_clear_status:

	gt9xx_hmi_i2c_write(ts, GT9XX_REG_STATUS, 0x00);
}

static irqreturn_t gt9xx_hmi_thread(int irq, void *dev_id)
{
	struct gt9xx_hmi *ts = dev_id;

	mutex_lock(&ts->lock);
	gt9xx_hmi_read_points(ts);
	mutex_unlock(&ts->lock);

	return IRQ_HANDLED;
}

static int gt9xx_hmi_probe(struct i2c_client *client,
			   const struct i2c_device_id *id)
{
	struct device *dev = &client->dev;
	struct device_node *np = dev->of_node;
	struct gt9xx_hmi *ts;
	u8 version[4];
	int ret;

	if (!i2c_check_functionality(client->adapter, I2C_FUNC_I2C))
		return -EOPNOTSUPP;

	ts = devm_kzalloc(dev, sizeof(*ts), GFP_KERNEL);
	if (!ts)
		return -ENOMEM;

	ts->client = client;
	ts->max_touch_id = GT9XX_MAX_TOUCH;
	ts->max_x = 1024;
	ts->max_y = 600;
	ts->irq_gpio = -ENOENT;
	ts->rst_gpio = -ENOENT;
	mutex_init(&ts->lock);

	if (np) {
		of_property_read_u32(np, "touchscreen-max-id", &ts->max_touch_id);
		of_property_read_u32(np, "touchscreen-size-x", &ts->max_x);
		of_property_read_u32(np, "touchscreen-size-y", &ts->max_y);

		ts->rst_gpio = of_get_named_gpio(np, "reset-gpios", 0);
		if (ts->rst_gpio == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		ts->irq_gpio = of_get_named_gpio(np, "irq-gpios", 0);
		if (ts->irq_gpio == -EPROBE_DEFER)
			return -EPROBE_DEFER;
	}

	if (ts->max_touch_id > GT9XX_MAX_SLOTS)
		ts->max_touch_id = GT9XX_MAX_SLOTS;

	i2c_set_clientdata(client, ts);

	if (gpio_is_valid(ts->irq_gpio)) {
		ret = devm_gpio_request_one(dev, ts->irq_gpio,
					    GPIOF_OUT_INIT_LOW, "gt9xx-int");
		if (ret) {
			dev_err(dev, "failed to request irq gpio %d: %d\n",
				ts->irq_gpio, ret);
			return ret;
		}
	}

	if (gpio_is_valid(ts->rst_gpio)) {
		ret = devm_gpio_request_one(dev, ts->rst_gpio,
					    GPIOF_OUT_INIT_HIGH, "gt9xx-rst");
		if (ret) {
			dev_err(dev, "failed to request reset gpio %d: %d\n",
				ts->rst_gpio, ret);
			return ret;
		}
	}

	gt9xx_hmi_reset(ts);

	ret = gt9xx_hmi_i2c_read(ts, GT9XX_REG_VERSION, version, sizeof(version));
	if (ret) {
		dev_err(dev, "GT9xx not found (i2c read failed: %d)\n", ret);
		return ret == -ENXIO ? -ENODEV : ret;
	}

	dev_info(dev, "GT9xx detected: %c%c%c\n", version[0], version[1], version[2]);

	ret = gt9xx_hmi_input_init(ts);
	if (ret)
		return ret;

	ts->irq = client->irq;
	if (ts->irq <= 0 && gpio_is_valid(ts->irq_gpio))
		ts->irq = gpio_to_irq(ts->irq_gpio);

	if (ts->irq <= 0) {
		dev_err(dev, "no valid irq for gt9xx\n");
		return -ENODEV;
	}

	ret = devm_request_threaded_irq(dev, ts->irq, NULL, gt9xx_hmi_thread,
					IRQF_ONESHOT | IRQF_TRIGGER_FALLING,
					GT9XX_HMI_NAME, ts);
	if (ret) {
		dev_err(dev, "failed to request threaded irq %d: %d\n",
			ts->irq, ret);
		return ret;
	}

	dev_info(dev, "gt9xx_hmi: probed (threaded irq %d, MT-B)\n", ts->irq);
	return 0;
}

static int gt9xx_hmi_remove(struct i2c_client *client)
{

	return 0;
}

static const struct i2c_device_id gt9xx_hmi_id[] = {
	{ "gt9xx_hmi", 0 },
	{ }
};
MODULE_DEVICE_TABLE(i2c, gt9xx_hmi_id);

static const struct of_device_id gt9xx_hmi_of_match[] = {
	{ .compatible = "goodix,gt9xx" },
	{ }
};
MODULE_DEVICE_TABLE(of, gt9xx_hmi_of_match);

static struct i2c_driver gt9xx_hmi_driver = {
	.driver = {
		.name = GT9XX_HMI_NAME,
		.of_match_table = gt9xx_hmi_of_match,
	},
	.probe = gt9xx_hmi_probe,
	.remove = gt9xx_hmi_remove,
	.id_table = gt9xx_hmi_id,
};
module_i2c_driver(gt9xx_hmi_driver);

MODULE_AUTHOR("HMI Project");
MODULE_DESCRIPTION("Goodix GT9xx HMI touchscreen driver (threaded irq, MT-B)");
MODULE_LICENSE("GPL");
