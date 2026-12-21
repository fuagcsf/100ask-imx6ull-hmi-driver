// SPDX-License-Identifier: GPL-2.0
// gpio_keys_hmi.c - HMI peripheral driver for i.MX6ULL (Linux 4.9.88)

#include <linux/kernel.h>
#include <linux/module.h>
#include <linux/platform_device.h>
#include <linux/input.h>
#include <linux/interrupt.h>
#include <linux/gpio.h>
#include <linux/of.h>
#include <linux/of_gpio.h>
#include <linux/slab.h>
#include <linux/workqueue.h>
#include <linux/delay.h>
#include <linux/jiffies.h>
#include <linux/device.h>
#include <linux/pm.h>

#define HMI_KEYS_MAX_KEYS	8
#define HMI_KEYS_DEBOUNCE_MS	20

struct hmi_gpio_keys;

struct hmi_gpio_key {
	struct hmi_gpio_keys *parent;
	struct delayed_work work;
	int gpio;
	int active_low;
	int debounce_ms;
	int irq;
	u32 code;
	u32 type;
	bool wakeup;
	int last_state;
	const char *label;
};

struct hmi_gpio_keys {
	struct device *dev;
	struct input_dev *input;
	int nkeys;
	struct hmi_gpio_key keys[];
};

static int hmi_gpio_key_get_state(struct hmi_gpio_key *k)
{
	int val;

	val = gpio_get_value(k->gpio);
	if (val < 0)
		return val;

	val = val ? 1 : 0;
	if (k->active_low)
		val = !val;

	return val;
}

static void hmi_gpio_key_report(struct hmi_gpio_key *k)
{
	struct input_dev *input = k->parent->input;
	int val = hmi_gpio_key_get_state(k);

	if (val < 0)
		return;

	if (val == k->last_state)
		return;
	k->last_state = val;

	input_event(input, k->type, k->code, val);
	input_sync(input);
}

static void hmi_gpio_key_work(struct work_struct *work)
{
	struct hmi_gpio_key *k =
		container_of(work, struct hmi_gpio_key, work.work);

	hmi_gpio_key_report(k);

	if (k->wakeup)
		pm_relax(k->parent->dev);
}

static irqreturn_t hmi_gpio_key_isr(int irq, void *dev_id)
{
	struct hmi_gpio_key *k = dev_id;

	if (k->wakeup)
		pm_stay_awake(k->parent->dev);

	mod_delayed_work(system_wq, &k->work,
			 msecs_to_jiffies(k->debounce_ms));

	return IRQ_HANDLED;
}

static int hmi_gpio_keys_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct device_node *np = dev->of_node;
	struct device_node *child;
	struct hmi_gpio_keys *priv;
	struct input_dev *input;
	int nkeys = 0, i = 0, wakeup = 0;
	int ret;

	if (!np)
		return -ENODEV;

	for_each_available_child_of_node(np, child)
		nkeys++;

	if (!nkeys)
		return -ENODEV;
	if (nkeys > HMI_KEYS_MAX_KEYS) {
		dev_err(dev, "too many keys: %d (max %d)\n", nkeys, HMI_KEYS_MAX_KEYS);
		return -EINVAL;
	}

	priv = devm_kzalloc(dev,
			    sizeof(*priv) + nkeys * sizeof(struct hmi_gpio_key),
			    GFP_KERNEL);
	if (!priv)
		return -ENOMEM;

	priv->dev = dev;
	priv->nkeys = nkeys;

	input = devm_input_allocate_device(dev);
	if (!input) {
		dev_err(dev, "failed to allocate input device\n");
		return -ENOMEM;
	}

	input->name = "hmi-gpio-keys";
	input->phys = "hmi-gpio-keys/input0";
	input->id.bustype = BUS_HOST;
	input->id.vendor = 0x0001;
	input->id.product = 0x0001;
	input->id.version = 0x0100;
	input->dev.parent = dev;

	priv->input = input;
	platform_set_drvdata(pdev, priv);

	for_each_available_child_of_node(np, child) {
		struct hmi_gpio_key *k = &priv->keys[i];
		u32 code, type = EV_KEY, debounce = HMI_KEYS_DEBOUNCE_MS;
		enum of_gpio_flags flags = 0;
		int gpio;

		k->parent = priv;

		if (of_property_read_u32(child, "linux,code", &code)) {
			dev_err(dev, "%s: missing linux,code\n", child->name);
			return -EINVAL;
		}

		of_property_read_u32(child, "linux,input-type", &type);
		of_property_read_u32(child, "debounce-interval", &debounce);

		gpio = of_get_named_gpio_flags(child, "gpios", 0, &flags);
		if (gpio == -EPROBE_DEFER)
			return -EPROBE_DEFER;
		if (!gpio_is_valid(gpio)) {
			dev_err(dev, "%s: invalid gpios (%d)\n", child->name, gpio);
			return -EINVAL;
		}

		ret = devm_gpio_request_one(dev, gpio, GPIOF_IN, child->name);
		if (ret) {
			dev_err(dev, "%s: failed to request gpio %d: %d\n",
				child->name, gpio, ret);
			return ret;
		}

		k->gpio = gpio;
		k->active_low = !!(flags & OF_GPIO_ACTIVE_LOW);
		k->type = type ? type : EV_KEY;
		k->code = code;
		k->debounce_ms = debounce ? debounce : HMI_KEYS_DEBOUNCE_MS;
		k->label = child->name;
		k->wakeup = of_property_read_bool(child, "wakeup-source") ||
			    of_property_read_bool(child, "gpio-key,wakeup");
		k->last_state = hmi_gpio_key_get_state(k);

		k->irq = gpio_to_irq(gpio);
		if (k->irq < 0) {
			dev_err(dev, "%s: cannot map gpio %d to irq: %d\n",
				child->name, gpio, k->irq);
			return k->irq;
		}

		INIT_DELAYED_WORK(&k->work, hmi_gpio_key_work);

		ret = devm_request_any_context_irq(dev, k->irq, hmi_gpio_key_isr,
						   IRQF_TRIGGER_RISING |
						   IRQF_TRIGGER_FALLING,
						   child->name, k);
		if (ret) {
			dev_err(dev, "%s: failed to request irq %d: %d\n",
				child->name, k->irq, ret);
			return ret;
		}

		input_set_capability(input, k->type, k->code);
		if (k->wakeup)
			wakeup = 1;
		i++;
	}

	ret = input_register_device(input);
	if (ret) {
		dev_err(dev, "failed to register input device: %d\n", ret);
		return ret;
	}

	device_init_wakeup(dev, wakeup);

	dev_info(dev, "hmi-gpio-keys: %d key(s) registered (state-change filter)\n", nkeys);
	return 0;
}

#ifdef CONFIG_PM_SLEEP
static int hmi_gpio_keys_suspend(struct device *dev)
{
	struct platform_device *pdev = to_platform_device(dev);
	struct hmi_gpio_keys *priv = platform_get_drvdata(pdev);
	int i;

	if (!device_may_wakeup(dev))
		return 0;

	for (i = 0; i < priv->nkeys; i++) {
		if (priv->keys[i].wakeup)
			enable_irq_wake(priv->keys[i].irq);
	}

	return 0;
}

static int hmi_gpio_keys_resume(struct device *dev)
{
	struct platform_device *pdev = to_platform_device(dev);
	struct hmi_gpio_keys *priv = platform_get_drvdata(pdev);
	int i;

	if (!device_may_wakeup(dev))
		return 0;

	for (i = 0; i < priv->nkeys; i++) {
		if (priv->keys[i].wakeup)
			disable_irq_wake(priv->keys[i].irq);
	}

	for (i = 0; i < priv->nkeys; i++)
		hmi_gpio_key_report(&priv->keys[i]);

	return 0;
}
#endif

static SIMPLE_DEV_PM_OPS(hmi_gpio_keys_pm_ops,
			 hmi_gpio_keys_suspend,
			 hmi_gpio_keys_resume);

static const struct of_device_id hmi_gpio_keys_of_match[] = {
	{ .compatible = "gpio-keys" },
	{ }
};
MODULE_DEVICE_TABLE(of, hmi_gpio_keys_of_match);

static struct platform_driver hmi_gpio_keys_driver = {
	.probe = hmi_gpio_keys_probe,
	.driver = {
		.name = "gpio-keys",
		.pm = &hmi_gpio_keys_pm_ops,
		.of_match_table = hmi_gpio_keys_of_match,
	},
};
module_platform_driver(hmi_gpio_keys_driver);

MODULE_AUTHOR("HMI Project");
MODULE_DESCRIPTION("HMI GPIO keys driver (gpio-keys subset, compiled into kernel tree)");
MODULE_LICENSE("GPL");
MODULE_ALIAS("platform:gpio-keys");
