.PHONY: run host demo
run:
	python3 host.py
	python3 -B run.py --irq-debug 1
	python3 -B run.py --irq-debug 0
host:
	python3 host.py
demo:
	python3 -B run.py --demo --metrics
